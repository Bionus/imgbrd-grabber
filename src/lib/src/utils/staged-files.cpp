#include "utils/staged-files.h"
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <filesystem>
#include "functions.h"
#include "logger.h"


StagedFiles::StagedFiles(QTemporaryDir &directory)
	: m_directory(directory)
{}

StagedFiles::~StagedFiles()
{
	for (const File &file : qAsConst(m_files)) {
		if (!file.temporary.isEmpty()) {
			QFile::remove(file.temporary);
		}
	}
}

bool StagedFiles::failed(const File &file)
{
	m_directory.setAutoRemove(false);
	log(QStringLiteral("Could not save `%1`. The working copy is at `%2`").arg(file.target, file.source), Logger::Error);
	return false;
}

bool StagedFiles::prepare(const QString &source, const QString &target, Overwrite overwrite)
{
	File file { source, target, {}, {}, overwrite };
	QTemporaryFile output;
	if (QFileInfo(source).isSymbolicLink()) {
		return failed(file);
	}
	file.digest = prepareTemporaryFile(source, target, output);
	if (file.digest.isEmpty() || output.fileName().isEmpty()) {
		return failed(file);
	}
	// Destroy the writer here. On Windows close() alone can leave its handle open.
	file.temporary = output.fileName();
	output.setAutoRemove(false);
	m_files.append(file);
	return true;
}

bool StagedFiles::commit(const std::function<bool()> &canCommit)
{
	for (const File &file : qAsConst(m_files)) {
		const QFileInfo temporary(file.temporary);
		if (!temporary.isFile() || temporary.isSymbolicLink() || temporary.size() != QFileInfo(file.source).size() || getFileMd5(file.temporary) != file.digest) {
			return failed(file);
		}
	}
	if (canCommit && !canCommit()) {
		return false;
	}
	for (File &file : m_files) {
		const QFileInfo target(file.target);
		if (target.isSymbolicLink()) {
			return failed(file);
		}
		if (file.overwrite == Overwrite::Never || (file.overwrite == Overwrite::Empty && !target.exists())) {
			if (!QFile::rename(file.temporary, file.target)) {
				return failed(file);
			}
		} else {
			if (target.exists() && (!target.isFile() || !target.isWritable() || (file.overwrite == Overwrite::Empty && target.size() != 0))) {
				return failed(file);
			}
			std::error_code error;
			std::filesystem::rename(QFileInfo(file.temporary).filesystemAbsoluteFilePath(), target.filesystemAbsoluteFilePath(), error);
			if (error) {
				return failed(file);
			}
		}
		file.temporary.clear();
		m_published = true;
		if (target.suffix().compare("xmp", Qt::CaseInsensitive) == 0 && (getFileMd5(file.target) != file.digest || getFileMd5(file.source) != file.digest)) {
			return failed(file);
		}
	}
	return true;
}
