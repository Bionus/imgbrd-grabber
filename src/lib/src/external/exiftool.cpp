#include "exiftool.h"
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include "logger.h"


Exiftool::Exiftool(QObject *parent)
	: QObject(parent)
{
	connect(&m_process, &QProcess::readyReadStandardError, this, &Exiftool::onError);
}


QString Exiftool::version(int msecs)
{
	QProcess process;
	process.start("exiftool", { "-ver" });

	if (!process.waitForStarted(msecs)) {
		return "";
	}
	if (!process.waitForFinished(msecs)) {
		process.kill();
		return "";
	}
	if (process.exitCode() != 0) {
		return "";
	}

	return QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed();
}


bool Exiftool::start(int msecs)
{
	if (m_process.state() != QProcess::NotRunning) {
		return true;
	}

	const QString program = "exiftool";
	const QStringList arguments { "-stay_open", "True", "-@", "-" };

	m_process.start(program, arguments);
	bool ok = m_process.waitForStarted(msecs);

	if (!ok) {
		log(QStringLiteral("Error starting exiftool: %1 (%2)").arg(m_process.errorString()).arg(m_process.error()));
	}

	return ok;
}

bool Exiftool::setMetadata(const QString &file, const QMap<QString, QString> &metadata, bool clear, bool keepColorProfile, SidecarFile sidecarFile, bool sidecarFileNoExtension, int msecs)
{
	QStringList commands;
	commands.append({ "-charset", "filename=utf8" });
	commands.append({ "-sep", ";" });
	for (auto it = metadata.constBegin(); it != metadata.constEnd(); ++it) {
		commands.append("-" + it.key() + "=" + it.value());
	}
	commands.append("-m"); // Ignore minor errors

	// Try to write metadata to the file first, unless we only want to write to the sidecar
	bool originalOk = true;
	if (sidecarFile != SidecarFile::Only) {
		QStringList originalFileCommands(commands);
		if (clear) {
			originalFileCommands.insert(2, "-all=");
			if (keepColorProfile) {
				originalFileCommands.insert(3, QStringList{ "--icc_profile:all", "-tagsfromfile", "@", "-colorspacetags" }.join("\n"));
			}
		}
		originalFileCommands.append("-overwrite_original");

		originalOk = execute(file, originalFileCommands.join("\n"), msecs);

		// Stop here if we only want to write to the original file
		if (sidecarFile == SidecarFile::No) {
			return originalOk;
		}

		// Stop here on success if we only want to write sidecar files on error
		if (originalOk && sidecarFile == SidecarFile::OnError) {
			return true;
		}
	}

	// If we're here, that means we either only want to write sidecar files, always want both, or an error occurred and we only write sidecars on error
	// Like for the file itself, don't keep a backup ("<sidecar>_original") when updating an existing sidecar file
	commands.append("-overwrite_original");
	const bool sidecarOk = execute(sidecarPath(file, sidecarFileNoExtension), commands.join("\n"), msecs);
	return sidecarOk && (sidecarFile != SidecarFile::Both || originalOk);
}

/**
 * Get the path of the XMP sidecar file of a given file.
 */
QString Exiftool::sidecarPath(const QString &file, bool sidecarFileNoExtension)
{
	const QFileInfo info(file);
	return (sidecarFileNoExtension ? info.path() + QDir::separator() + info.completeBaseName() : file) + ".xmp";
}

bool Exiftool::execute(const QString &file, const QString &command, int msecs)
{
	if (m_process.state() != QProcess::Running) {
		log(QStringLiteral("Cannot execute command since Exiftool is not running"));
		return false;
	}

	// Number the commands, to ignore the late answer of a previous one that timed out
	const QString number = QString::number(++m_commandNumber);
	const QString ready = "{ready" + number + "}";
	const QString toWrite = (command.isEmpty() ? "" : command + "\n") + file + "\n-execute" + number + "\n";
	m_process.write(toWrite.toUtf8());

	m_process.setReadChannel(QProcess::StandardOutput);

	// The output can be received in several parts
	QByteArray data;
	while (m_process.waitForReadyRead(msecs)) {
		data.append(m_process.readAllStandardOutput());
		const QString output = QString::fromLocal8Bit(data).trimmed();
		if (output.endsWith(ready)) {
			log(QString("[Exiftool] %1").arg(output), Logger::Debug);
			// When no property is writable, Exiftool can send only the ready marker.
			const QString result = output.section("{ready", -2, -2).section('}', -1).trimmed();
			return !result.isEmpty() && !result.contains("due to errors");
		}
	}

	return false;
}

bool Exiftool::stop(int msecs)
{
	if (m_process.state() == QProcess::NotRunning) {
		return true;
	}

	m_process.write("-stay_open\nFalse\n");
	m_process.closeWriteChannel();
	return m_process.waitForFinished(msecs);
}


void Exiftool::onError()
{
	const QString output = QString::fromLocal8Bit(m_process.readAllStandardError()).trimmed();
	const Logger::LogLevel logLevel = output.startsWith("Warning:") ? Logger::Warning : Logger::Error;
	log(QString("[Exiftool] %1").arg(output), logLevel);
}
