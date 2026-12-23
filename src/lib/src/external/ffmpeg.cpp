#include "ffmpeg.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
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

static QStringList ugoiraEncodingOptions(const QString &extension, qsizetype frameCount, int finalDelay)
{
	if (extension == QStringLiteral("gif")) {
		return { "-filter_complex", "[0:v]split[a][b];[a]palettegen=stats_mode=diff[p];[b][p]paletteuse=dither=bayer:bayer_scale=5:diff_mode=rectangle", "-fps_mode", "passthrough", "-final_delay", QString::number(finalDelay / 10) };
	}
	if (extension == QStringLiteral("apng")) {
		return { "-vf", "format=rgba", "-c:v", "apng", "-plays", "0", "-fps_mode", "passthrough", "-final_delay", QString::number(finalDelay) + "/1000" };
	}
	if (extension == QStringLiteral("webp")) {
		return { "-c:v", "libwebp_anim", "-pix_fmt", "yuva420p", "-lossless", "0", "-compression_level", "5", "-quality", "100", "-loop", "0", "-fps_mode", "passthrough" };
	}

	// Matroska and WebM also need an explicit duration for the last packet.
	// All earlier durations are the distance to the next timestamp, in milliseconds.
	QStringList params = extension == QStringLiteral("webm")
		? QStringList { "-c:v", "libvpx-vp9", "-lossless", "0", "-crf", "15", "-b", "0", "-fps_mode", "passthrough" }
		: QStringList { "-c:v", "copy" };
	params.append({ "-bsf:v", QStringLiteral("setts=duration=if(eq(N\\,%1)\\,%2\\,NEXT_PTS-PTS)").arg(frameCount - 1).arg(finalDelay) });
	return params;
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
	if (!tmpDir.isValid() || !unzipFile(file, tmpDir.path(), true)) {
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
	// The concat demuxer requires -safe 0 for per-file options. Only allow
	// simple local filenames, including those supplied by the metadata API.
	static const QRegularExpression safeName(QStringLiteral("\\A[a-zA-Z0-9_-][a-zA-Z0-9_.-]*\\z"));
	const bool webp = extension == QStringLiteral("webp");
	const bool gif = extension == QStringLiteral("gif");
	constexpr int frameInterval = 40;
	QList<int> delays;
	qint64 elapsed = 0;
	qint64 encoded = 0;
	int duration = 0;
	QString ffconcat = "ffconcat version 1.0\n";
	for (qsizetype i = 0; i < frameInformation.size(); ++i) {
		const auto &frame = frameInformation.at(i);
		const QString &name = frame.first.isEmpty() ? frameFiles.at(i) : frame.first;
		if (!safeName.match(name).hasMatch() || frame.second <= 0) {
			log(QStringLiteral("Invalid ugoira frame name or delay at frame %1").arg(i), Logger::Error);
			return file;
		}
		ffconcat += "file " + name + '\n';
		duration = frame.second;
		if (webp) {
			// libwebp_anim estimates the final delay. Restore exact timings after encoding.
			duration = frameInterval;
			delays.append(frame.second);
		} else {
			// The default 25 fps input time base rounds timestamps to multiples of 40 ms.
			ffconcat += "option framerate 1000\n";
			if (gif) {
				// Round cumulative timestamps to centiseconds so errors do not accumulate.
				elapsed += frame.second;
				const qint64 ticks = qMax<qint64>(1, (elapsed + 5) / 10 - encoded);
				if (ticks > 65535) {
					log(QStringLiteral("Ugoira frame delay exceeds the GIF limit"), Logger::Error);
					return file;
				}
				encoded += ticks;
				duration = int(ticks * 10);
			}
		}
		ffconcat += "duration " + QString::number(duration / 1000.0, 'f', 3) + '\n';
	}
	const QByteArray manifest = ffconcat.toUtf8();
	if (ffconcatFile.write(manifest) != manifest.size() || !ffconcatFile.flush()) {
		log(QStringLiteral("Could not write temporary ffconcat file: `%1`").arg(ffconcatFile.fileName()), Logger::Error);
		return file;
	}
	ffconcatFile.close();

	// Build the params
	QStringList params = { overwrite ? "-y" : "-n", "-loglevel", "error", "-xerror", "-protocol_whitelist", "file", "-safe", "0", "-i", ffconcatFile.fileName() };
	params.append(ugoiraEncodingOptions(extension, frameInformation.size(), duration));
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
