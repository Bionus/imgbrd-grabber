#include "file-utils.h"
#include "logger.h"
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QString>
#include <QStringList>
#include <filesystem>
#include <system_error>
#ifdef Q_OS_WIN
	#include <qt_windows.h>
	#include <string>
#endif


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

#ifdef Q_OS_WIN
	// Match Qt's QFSFileEnginePrivate::longFileName. The extended path prefix
	// disables Windows normalization, so resolve the name before adding it.
	static std::filesystem::path longFileName(const QString &path, std::error_code &error)
	{
		const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
		if (native.rfind(L"\\\\?\\", 0) == 0 || native.rfind(L"\\\\.\\", 0) == 0) {
			return native;
		}

		std::wstring resolved(qMax<size_t>(MAX_PATH, native.size() + 1), L'\0');
		DWORD length = GetFullPathNameW(native.c_str(), static_cast<DWORD>(resolved.size()), resolved.data(), nullptr);
		if (length >= resolved.size()) {
			resolved.resize(length);
			length = GetFullPathNameW(native.c_str(), length, resolved.data(), nullptr);
		}
		if (length == 0) {
			const DWORD code = GetLastError();
			error.assign(static_cast<int>(code), std::system_category());
			return {};
		}
		if (length >= resolved.size() || resolved.rfind(L"\\\\.\\", 0) == 0) {
			error.assign(ERROR_INVALID_NAME, std::system_category());
			return {};
		}
		resolved.resize(length);
		// Qt preserves a trailing space that GetFullPathNameW strips.
		if (path.endsWith(' ')) {
			resolved += L' ';
		}
		if (resolved.rfind(L"\\\\", 0) == 0) {
			return L"\\\\?\\UNC\\" + resolved.substr(2);
		}
		return L"\\\\?\\" + resolved;
	}

	static bool createDirectories(const QFileInfo &info, std::error_code &error)
	{
		// A device name can be hidden by a child component. Resolve each
		// missing parent separately, just like QDir::mkpath.
		QStringList missing;
		QFileInfo current(QDir::cleanPath(info.absoluteFilePath()));
		while (!current.isDir()) {
			missing.prepend(current.filePath());
			if (current.isRoot() || current.path() == current.filePath()) {
				break;
			}
			current.setFile(current.path());
		}
		for (const QString &dir : missing) {
			const auto path = longFileName(dir, error);
			if (error) {
				return false;
			}
			if (!std::filesystem::create_directory(path, error) && (error || !std::filesystem::is_directory(path, error))) {
				return false;
			}
		}
		return true;
	}
#else
	static bool createDirectories(const QFileInfo &info, std::error_code &error)
	{
		const std::filesystem::path path = info.filesystemFilePath();
		std::filesystem::create_directories(path, error);
		// Some standard libraries report success for an existing file.
		return !error && std::filesystem::is_directory(path, error);
	}
#endif

bool ensureDirectoryExists(const QString &dir)
{
	if (dir.isEmpty()) {
		log(QStringLiteral("Could not create directory: empty path."), Logger::Error);
		return false;
	}

	// Native filesystem calls would silently truncate a path at a null character.
	if (dir.contains(QChar::Null)) {
		log(QStringLiteral("Could not create directory %1 (path contains a null character).").arg(dir), Logger::Error);
		return false;
	}

	const QFileInfo info(dir);
	QString reason;
	if (!info.isNativePath()) {
		// mkpath uses the receiver's file engine, which matters for Android
		// content URIs and Qt resources.
		if (info.isDir() || QDir(dir).mkpath(dir)) {
			return true;
		}
		reason = QStringLiteral("Qt file engine did not provide an error description");
	} else {
		// An existing file is a blocker, regardless of how the standard library
		// reports a create request for an already existing path.
		std::error_code error;
		if (info.isDir() || (!info.exists() && createDirectories(info, error))) {
			return true;
		}
		if (!error) {
			error = std::make_error_code(std::errc::not_a_directory);
		}
		reason = QStringLiteral("%1, %2 error %3")
			.arg(QString::fromLocal8Bit(error.message().c_str()).trimmed(), QString::fromLatin1(error.category().name()))
			.arg(error.value());
	}

	log(QStringLiteral("Could not create directory %1 (%2).").arg(dir, reason), Logger::Error);
	return false;
}
