#include "file-utils.h"
#include "logger.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QString>
#include <QStringList>


bool copyRecursively(QString srcFilePath, QString tgtFilePath, bool overwrite)
{
	// Trim directory names of their trailing slashes
	if (srcFilePath.endsWith(QDir::separator())) {
		srcFilePath.chop(1);
	}
	if (tgtFilePath.endsWith(QDir::separator())) {
		tgtFilePath.chop(1);
	}

	// Directly copy files using Qt function
	if (!QFileInfo(srcFilePath).isDir()) {
		if (QFile::exists(tgtFilePath)) {
			if (overwrite) {
				QFile::remove(tgtFilePath);
			} else {
				return false;
			}
		}
		return QFile(srcFilePath).copy(tgtFilePath);
	}

	// Try to create the target directory
	QDir targetDir(tgtFilePath);
	targetDir.cdUp();
	if (!targetDir.mkpath(QDir(tgtFilePath).dirName())) {
		return false;
	}

	QDir sourceDir(srcFilePath);
	const QStringList fileNames = sourceDir.entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
	for (const QString &fileName : fileNames) {
		const QString newSrcFilePath = srcFilePath + QDir::separator() + fileName;
		const QString newTgtFilePath = tgtFilePath + QDir::separator() + fileName;
		if (!copyRecursively(newSrcFilePath, newTgtFilePath, overwrite)) {
			return false;
		}
	}

	return true;
}

static bool transferFile(QFile &source, QFileDevice &output)
{
	const qint64 size = source.size();
	if (size <= 0) {
		return false;
	}
	while (!source.atEnd()) {
		const QByteArray chunk = source.read(1024 * 1024);
		if (chunk.isEmpty() || output.write(chunk) != chunk.size()) {
			return false;
		}
	}
	return source.error() == QFileDevice::NoError && output.pos() == size && output.flush();
}

// Leave commit to the caller so it can recheck the destination after a long transfer.
bool prepareFileReplacement(const QString &sourcePath, QSaveFile &output)
{
	QFile source(sourcePath);
	output.setDirectWriteFallback(false);
	return source.open(QIODevice::ReadOnly) && output.open(QIODevice::WriteOnly) && transferFile(source, output);
}

bool prepareNewFile(const QString &sourcePath, const QString &destination, QTemporaryFile &output)
{
	// The final rename must stay on the destination filesystem, even if the
	// configured work directory is on a different drive.
	// Use a short unique name even when the final name is near the length limit.
	const QFileInfo target(destination);
	output.setFileTemplate(target.dir().filePath(".grabber-XXXXXX." + target.suffix() + ".tmp"));
	QFile source(sourcePath);
	if (!source.open(QIODevice::ReadOnly) || !output.open() || !transferFile(source, output)) {
		return false;
	}
	output.setPermissions(source.permissions());
	return true;
}

bool commitNewFile(QTemporaryFile &output, const QString &destination)
{
	// A sidecar created by another program always wins. QTemporaryFile::rename
	// will neither overwrite it nor fall back to copying to the final name.
	if (!output.rename(destination)) {
		return false;
	}
	output.setAutoRemove(false);
	return true;
}

bool safeCopyFile(const QString &from, const QString &filePath, bool backup)
{
	// Copy the file to a "bak" file to ensure no data is lost
	const QString backupFilePath = filePath + ".bak";
	if (QFile::exists(filePath)) {
		if (QFile::exists(backupFilePath) && !QFile::remove(backupFilePath)) {
			return false;
		}
		if (!QFile::rename(filePath, backupFilePath)) {
			return false;
		}
	}

	// Try to copy the file, otherwise restore the backup
	if (!QFile::copy(from, filePath)) {
		QFile::rename(backupFilePath, filePath);
		return false;
	}

	// Clean-up backup file
	if (!backup) {
		QFile::remove(backupFilePath);
	}
	return true;
}

bool safeWriteFile(const QString &filePath, const QByteArray &data, bool backup)
{
	// Copy the file to a "bak" file to ensure no data is lost
	if (backup) {
		const QString backupFilePath = filePath + ".bak";
		if (QFile::exists(backupFilePath) && !QFile::remove(backupFilePath)) {
			return false;
		}
		if (!QFile::copy(filePath, backupFilePath)) {
			return false;
		}
	}

	// Use QSaveFile to safely write data to the file
	QSaveFile file(filePath);
	if (!file.open(QFile::WriteOnly | QFile::Text | QFile::Truncate)) {
		return false;
	}
	file.write(data);
	return file.commit();
}

bool ensureFileParent(const QString &filePath)
{
	const QString parentDir = QFileInfo(filePath).absolutePath();
	if (QDir().exists(parentDir)) {
		return true;
	}
	return QDir().mkpath(parentDir);
}

bool writeFile(const QString &filePath, const QByteArray &data)
{
	// Ensure the parent directory exists
	if (!ensureFileParent(filePath)) {
		log(QStringLiteral("Could not create parent directory for file `%1`").arg(filePath), Logger::Error);
		return false;
	}

	// Write the data to the disk
	QFile file(filePath);
	if (!file.open(QFile::WriteOnly | QFile::Truncate)) {
		log(QStringLiteral("Could not open file `%1` for writing: error %2 (%3)").arg(filePath, file.errorString(), QString::number(file.error())), Logger::Error);
		return false;
	}
	file.write(data);
	file.close();

	return true;
}
