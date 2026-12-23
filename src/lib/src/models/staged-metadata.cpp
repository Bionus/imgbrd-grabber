#include "models/staged-metadata.h"
#include <QFileInfo>
#include <QTemporaryDir>
#include "logger.h"
#include "utils/file-utils.h"


StagedMetadata::StagedMetadata(QTemporaryDir &directory)
	: m_directory(directory)
{}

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
	m_sidecar.setFileName(target);
	const bool prepared = replace
		? !QFileInfo(target).isSymbolicLink() && prepareFileReplacement(source, m_sidecar)
		: prepareNewFile(source, target, m_newSidecar);
	return prepared || failed(source, target);
}

bool StagedMetadata::commit(bool &mediaReplaced)
{
	if (m_media.isOpen()) {
		if (!m_media.commit()) {
			return failed(m_mediaSource, m_media.fileName());
		}
		mediaReplaced = true;
	}
	if (m_sidecar.isOpen() || m_newSidecar.isOpen()) {
		const bool saved = m_sidecar.isOpen() ? m_sidecar.commit() : commitNewFile(m_newSidecar, m_sidecar.fileName());
		if (!saved) {
			return failed(m_sidecarSource, m_sidecar.fileName());
		}
	}
	return true;
}
