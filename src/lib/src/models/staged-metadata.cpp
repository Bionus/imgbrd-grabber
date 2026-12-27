#include "models/staged-metadata.h"
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <filesystem>
#include "functions.h"
#include "logger.h"


StagedMetadata::StagedMetadata(QTemporaryDir &directory)
	: m_directory(directory)
{}

StagedMetadata::~StagedMetadata()
{
	if (!m_replacement.isEmpty()) {
		QFile::remove(m_replacement);
	}
}

bool StagedMetadata::failed(const QString &source, const QString &target)
{
	m_directory.setAutoRemove(false);
	log(QStringLiteral("Could not update `%1`. The working copy is at `%2`").arg(target, source), Logger::Error);
	return false;
}

bool StagedMetadata::prepareMedia(const QString &source, const QString &target)
{
	m_mediaSource = source;
	m_media.setFileName(target);
	return prepareFileReplacement(source, m_media) || failed(source, target);
}

bool StagedMetadata::prepareSidecar(const QString &source, const QString &target, bool replace)
{
	m_sidecarSource = source;
	m_sidecarTarget = target;
	if (!replace) {
		return prepareNewFile(source, target, m_newSidecar) || failed(source, target);
	}

	// On Windows QSaveFile can rename an open handle. A WebDAV server may
	// still have an empty file until the writer closes. Destroy the temporary
	// file object here: QTemporaryFile::close() alone can keep the handle open.
	const QFileInfo original(target);
	QTemporaryFile replacement;
	if (!original.isFile() || original.isSymbolicLink() || !original.isWritable()
		|| !prepareNewFile(source, target, replacement) || replacement.fileName().isEmpty()) {
		return failed(source, target);
	}
	m_originalSize = original.size();
	m_originalModified = original.lastModified();
	m_replacement = replacement.fileName();
	replacement.setAutoRemove(false);
	return true;
}

static bool matchesSidecar(const QString &source, const QString &path)
{
	const QFileInfo file(path);
	if (!file.isFile() || file.isSymbolicLink() || file.size() <= 0 || file.size() != QFileInfo(source).size()) {
		return false;
	}
	const QString digest = getFileMd5(source);
	return !digest.isEmpty() && getFileMd5(path) == digest;
}

bool StagedMetadata::commit(bool &mediaReplaced)
{
	if (!m_replacement.isEmpty() && !matchesSidecar(m_sidecarSource, m_replacement)) {
		return failed(m_sidecarSource, m_sidecarTarget);
	}
	if (m_media.isOpen()) {
		if (!m_media.commit()) {
			return failed(m_mediaSource, m_media.fileName());
		}
		mediaReplaced = true;
	}
	if (!m_replacement.isEmpty()) {
		// Reading back the staged XMP or committing the media can take time.
		// Do not overwrite a sidecar another writer filled in the meantime.
		const QFileInfo current(m_sidecarTarget);
		if (!current.isFile() || current.isSymbolicLink() || current.size() != m_originalSize || current.lastModified() != m_originalModified) {
			return failed(m_sidecarSource, m_sidecarTarget);
		}
		// Same directory, one rename. Never delete the original to make room.
		std::error_code error;
		std::filesystem::rename(QFileInfo(m_replacement).filesystemAbsoluteFilePath(), current.filesystemAbsoluteFilePath(), error);
		if (error) {
			return failed(m_sidecarSource, m_sidecarTarget);
		}
		m_replacement.clear();
	} else if (m_newSidecar.isOpen() && !commitNewFile(m_newSidecar, m_sidecarTarget)) {
		return failed(m_sidecarSource, m_sidecarTarget);
	}
	if (!m_sidecarTarget.isEmpty() && !matchesSidecar(m_sidecarSource, m_sidecarTarget)) {
		return failed(m_sidecarSource, m_sidecarTarget);
	}
	return true;
}
