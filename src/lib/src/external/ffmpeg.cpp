#include "ffmpeg.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include "functions.h"
#include "logger.h"
#include "utils/webp.h"
#include "utils/zip.h"


QString FFmpeg::version(int msecs)
{
	QProcess process;
	process.start("ffmpeg", { "-version" });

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

	const QString output = QString::fromLocal8Bit(process.readAllStandardOutput());
	QString line = output.split("\n").first().trimmed();

	if (line.startsWith("ffmpeg version ")) {
		line = line.mid(15);
	}

	const qsizetype index = line.indexOf("Copyright");
	if (index != -1) {
		return line.left(index).trimmed();
	}

	return line.trimmed();
}


QString FFmpeg::convert(const QString &file, const QString &extension, bool overwrite, bool deleteOriginal, int msecs)
{
	// Since the method takes an extension, build an absolute path to the input file with that extension
	const QFileInfo info(file);
	QString destination = info.path() + QDir::separator() + info.completeBaseName() + "." + extension;

	// Ensure the operation is safe to do
	if (!QFile::exists(file)) {
		log(QStringLiteral("Cannot convert file that does not exist: `%1`").arg(file), Logger::Error);
		return file;
	}
	if (QFile::exists(destination) && !overwrite) {
		log(QStringLiteral("Converting the file `%1` would overwrite another file: `%2`").arg(file, destination), Logger::Error);
		return file;
	}

	// Most video codecs require even dimensions, as well as some image formats
	static const QStringList evenDimensionsFormats {"mp4", "mkv", "mov", "avi", "webm", "wmv", "mpg", "mpeg", "m4v", "ts", "flv", "3gp", "avif", "heic", "heif", "webp"};
	const QStringList filters = evenDimensionsFormats.contains(extension) ? QStringList {"-vf", "crop=trunc(iw/2)*2:trunc(ih/2)*2"} : QStringList();

	// Execute the conversion command
	const QStringList params = QStringList() << (overwrite ? "-y" : "-n") << "-loglevel" << "error" << "-i" << file << filters << destination;
	if (!executeConvert(file, destination, deleteOriginal, params, msecs)) {
		return file;
	}
	return destination;
}

QString FFmpeg::remux(const QString &file, const QString &extension, bool overwrite, bool deleteOriginal, int msecs)
{
	// Since the method takes an extension, build an absolute path to the input file with that extension
	const QFileInfo info(file);
	QString destination = info.path() + QDir::separator() + info.completeBaseName() + "." + extension;

	// Ensure the operation is safe to do
	if (!QFile::exists(file)) {
		log(QStringLiteral("Cannot remux file that does not exist: `%1`").arg(file), Logger::Error);
		return file;
	}
	if (QFile::exists(destination) && !overwrite) {
		log(QStringLiteral("Remuxing the file `%1` would overwrite another file: `%2`").arg(file, destination), Logger::Error);
		return file;
	}

	// Execute the conversion command
	const QStringList params = { overwrite ? "-y" : "-n", "-loglevel", "error", "-i", file, "-c", "copy", destination };
	if (!executeConvert(file, destination, deleteOriginal, params, msecs)) {
		return file;
	}
	return destination;
}

QString FFmpeg::convertUgoira(const QString &file, const QList<QPair<QString, int>> &frameInformation, const QString &extension, bool overwrite, bool deleteOriginal, int msecs)
{
	// Since the method takes an extension, build an absolute path to the input file with that extension
	const QFileInfo info(file);
	QString destination = info.path() + QDir::separator() + info.completeBaseName() + "." + extension;

	// Ensure the operation is safe to do
	if (info.suffix() != QStringLiteral("zip")) {
		log(QStringLiteral("Cannot convert ugoira file that is not a ZIP: `%1`").arg(file), Logger::Error);
		return file;
	}
	if (!QFile::exists(file)) {
		log(QStringLiteral("Cannot convert ugoira file that does not exist: `%1`").arg(file), Logger::Error);
		return file;
	}
	if (QFile::exists(destination) && !overwrite) {
		log(QStringLiteral("Converting the ugoira file `%1` would overwrite another file: `%2`").arg(file, destination), Logger::Error);
		return file;
	}

	if (frameInformation.isEmpty()) {
		log(QStringLiteral("No ugoira frame timings available for `%1`, keeping the ZIP").arg(file), Logger::Warning);
		return file;
	}

	// Extract the ugoira ZIP file
	QTemporaryDir tmpDir;
	if (!tmpDir.isValid() || !unzipFile(file, tmpDir.path())) {
		log(QStringLiteral("Could not extract ugoira ZIP file `%1` into directory: `%2`").arg(file, destination), Logger::Error);
		return file;
	}

	// List all frame files from the ZIP
	QStringList frameFiles = QDir(tmpDir.path()).entryList(QDir::Files | QDir::NoDotAndDotDot);
	frameFiles.removeIf([](const QString &frameFile) { return frameFile.endsWith(".json"); }); // Exclude JSON metadata files (TODO: use it instead of frameInformation)
	if (frameInformation.count() != frameFiles.count()) {
		log(QStringLiteral("Invalid file count in ZIP file `%1`: %2 / %3").arg(file, QString::number(frameFiles.count()), QString::number(frameInformation.count())), Logger::Error);
		return file;
	}

	// Build the ffmpeg concatenation string
	QFile ffconcatFile(tmpDir.filePath("ffconcat.txt"));
	if (!ffconcatFile.open(QFile::WriteOnly)) {
		log(QStringLiteral("Could not create temporary ffconcat file: `%1`").arg(ffconcatFile.fileName()), Logger::Error);
		return file;
	}
	// FFmpeg rounds image timestamps to its input time base and libwebp_anim
	// estimates the final delay. Encode at 25 fps, then restore exact milliseconds.
	const bool webp = extension == QStringLiteral("webp");
	constexpr int frameInterval = 40;
	QList<int> delays;
	QString ffconcat = "ffconcat version 1.0\n";
	for (const auto &frame : frameInformation) {
		ffconcat += "file " + (frame.first.isEmpty() ? frameFiles.takeFirst() : frame.first) + '\n';
		if (webp) {
			delays.append(frame.second);
		}
		ffconcat += "duration " + QString::number(float(webp ? frameInterval : frame.second) / 1000) + '\n';
	}
	const QByteArray manifest = ffconcat.toUtf8();
	if (ffconcatFile.write(manifest) != manifest.size() || !ffconcatFile.flush()) {
		log(QStringLiteral("Could not write temporary ffconcat file: `%1`").arg(ffconcatFile.fileName()), Logger::Error);
		return file;
	}
	ffconcatFile.close();

	// Build the params
	QStringList params = { overwrite ? "-y" : "-n", "-loglevel", "error", "-i", ffconcatFile.fileName() };
	if (extension == QStringLiteral("gif")) {
		params.append({ "-filter_complex", "[0:v]split[a][b];[a]palettegen=stats_mode=diff[p];[b][p]paletteuse=dither=bayer:bayer_scale=5:diff_mode=rectangle", "-fps_mode", "passthrough" });
	} else if (extension == QStringLiteral("apng")) {
		params.append({ "-vf", "format=rgba", "-c:v", "apng", "-plays", "0", "-fps_mode", "passthrough" });
	} else if (webp) {
		params.append({ "-xerror", "-c:v", "libwebp_anim", "-pix_fmt", "yuva420p", "-lossless", "0", "-compression_level", "5", "-quality", "100", "-loop", "0", "-fps_mode", "passthrough" });
	} else if (extension == QStringLiteral("webm")) {
		params.append({ "-c:v", "libvpx-vp9", "-lossless", "0", "-crf", "15", "-b", "0", "-fps_mode", "passthrough" });
	} else {
		params.append({ "-c:v", "copy" });
	}
	params.append(destination);

	// Keep the ZIP until both encoding and timing restoration have succeeded.
	if (!executeConvert(file, destination, false, params, msecs)) {
		return file;
	}
	if (webp) {
		QFile output(destination);
		if (!output.open(QIODevice::ReadWrite | QIODevice::ExistingOnly) || !setWebpFrameDelays(output, delays, frameInterval) || !output.flush()) {
			output.remove();
			log(QStringLiteral("Could not restore ugoira frame timings in `%1`, keeping the ZIP").arg(destination), Logger::Error);
			return file;
		}
	}
	if (deleteOriginal) {
		QFile::remove(file);
	}
	return destination;
}

QString FFmpeg::getVideoCodec(const QString &file, int msecs)
{
	QStringList params = {
		"-v", "error",
		"-select_streams", "v:0",
		"-show_entries", "stream=codec_name",
		"-of", "default=noprint_wrappers=1:nokey=1",
		file,
	};
	return probe(params, msecs);
}


bool FFmpeg::executeConvert(const QString &file, const QString &destination, bool deleteOriginal, const QStringList &params, int msecs)
{
	// Execute the command
	if (!execute(params, msecs)) {
		// Cleanup failed conversions
		if (QFile::exists(destination)) {
			log(QStringLiteral("Cleaning up failed conversion target file: `%1`").arg(destination), Logger::Warning);
			QFile::remove(destination);
		}

		return false;
	}

	// Copy file creation information
	setFileCreationDate(destination, QFileInfo(file).lastModified());

	// On success, delete the original file if requested
	if (deleteOriginal) {
		QFile::remove(file);
	}

	return true;
}

bool FFmpeg::execute(const QStringList &params, int msecs)
{
	log(QString("[FFmpeg] %1 %2").arg("ffmpeg").arg(params.join(" ")), Logger::Debug);
	QProcess process;
	process.start("ffmpeg", params);

	// Ensure the process started successfully
	if (!process.waitForStarted(msecs)) {
		log(QStringLiteral("Could not start FFmpeg"));
		return false;
	}

	// Wait for FFmpeg to finish
	bool finishedOk = process.waitForFinished(msecs);
	bool didntCrash = process.exitStatus() == QProcess::NormalExit;
	bool exitCodeOk = process.exitCode() == 0;
	bool ok = finishedOk && didntCrash && exitCodeOk;

	// Print stdout and stderr to the log
	const QString standardOutput = QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed();
	if (!standardOutput.isEmpty()) {
		log(QString("[FFmpeg] %1").arg(standardOutput), Logger::Debug);
	}
	const QString standardError = QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
	if (!standardError.isEmpty()) {
		log(QString("[FFmpeg] %1").arg(standardError), Logger::Error);
	}

	return ok;
}

QString FFmpeg::probe(const QStringList &params, int msecs)
{
	QProcess process;
	process.start("ffprobe", params);

	// Ensure the process started successfully
	if (!process.waitForStarted(msecs)) {
		log(QStringLiteral("Could not start FFprobe"));
		return {};
	}

	// Wait for FFprobe to finish
	bool finishedOk = process.waitForFinished(msecs);
	bool didntCrash = process.exitStatus() == QProcess::NormalExit;
	bool exitCodeOk = process.exitCode() == 0;
	bool ok = finishedOk && didntCrash && exitCodeOk;
	if (!ok) {
		return {};
	}

	// Print stderr to the log
	const QString standardError = QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
	if (!standardError.isEmpty()) {
		log(QString("[FFprobe] %1").arg(standardError), Logger::Error);
	}

	return QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed();
}
