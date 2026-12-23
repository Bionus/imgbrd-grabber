#include <QDir>
#include <QFile>
#include <QHash>
#include <QScopeGuard>
#include <QScopedPointer>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#ifdef Q_OS_UNIX
	#include <signal.h>
	#include <sys/resource.h>
#endif
#include "catch.h"
#include "downloader/image-downloader.h"
#include "external/ffmpeg.h"
#include "functions.h"
#include "logger.h"
#include "models/image.h"
#include "models/image-factory.h"
#include "models/profile.h"
#include "models/site.h"
#include "source-helpers.h"
#include "utils/zip.h"


TEST_CASE("Ugoira rejects incomplete or invalid frame information before encoding")
{
	QTemporaryDir dir;
	const QString zip = dir.filePath("animation.zip");
	REQUIRE(createZip(zip, {{ "tests/resources/image_1x1.png", "one.png" }}));
	REQUIRE(FFmpeg::convertUgoira(zip, {}, "gif") == zip);
	REQUIRE(FFmpeg::convertUgoira(zip, {{ "one.png", 0 }}, "gif") == zip);
	REQUIRE(FFmpeg::convertUgoira(zip, {{ "one.png", 655360 }}, "gif") == zip);
	REQUIRE(QFile::exists(zip));
	REQUIRE_FALSE(QFile::exists(dir.filePath("animation.gif")));
}


#ifdef Q_OS_UNIX
	// Capture the actual command line and concat file independently of installed codecs.
	static void installTestEncoder(const QTemporaryDir &dir, const QByteArray &output)
	{
		QFile encoder(dir.filePath("ffmpeg"));
		REQUIRE(encoder.open(QIODevice::WriteOnly));
		encoder.write("#!/bin/sh\nset -eu\ninput=no\nfor arg do\n"
			"  if [ \"$input\" = yes ]; then cp \"$arg\" \"$0.concat\"; input=no; fi\n  if [ \"$arg\" = -i ]; then input=yes; fi\n"
			"  last=$arg\n"
			"done\n");
		encoder.write(output);
		encoder.close();
		REQUIRE(encoder.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
		REQUIRE(qputenv("PATH", dir.path().toUtf8() + ":" + qgetenv("PATH")));
	}

	// Make writes above 1 KiB fail with EFBIG without filling the disk.
	// Restore both process settings before checking the result.
	template <typename Operation>
	static void withSmallFileLimit(Operation operation)
	{
		struct rlimit original;
		REQUIRE(getrlimit(RLIMIT_FSIZE, &original) == 0);
		struct sigaction previous;
		struct sigaction ignore = {};
		ignore.sa_handler = SIG_IGN;
		sigemptyset(&ignore.sa_mask);
		REQUIRE(sigaction(SIGXFSZ, &ignore, &previous) == 0);
		const auto restoreSignal = qScopeGuard([previous]() { sigaction(SIGXFSZ, &previous, nullptr); });
		auto limited = original;
		limited.rlim_cur = 1024;
		REQUIRE(setrlimit(RLIMIT_FSIZE, &limited) == 0);
		const auto restoreLimit = qScopeGuard([original]() { setrlimit(RLIMIT_FSIZE, &original); });
		operation();
	}

	TEST_CASE("An incomplete concat manifest keeps the ZIP and never starts the encoder")
	{
		QTemporaryDir dir;
		REQUIRE(dir.isValid());
		const auto path = qgetenv("PATH");
		const auto restore = qScopeGuard([path]() { qputenv("PATH", path); });
		installTestEncoder(dir, "printf converted > \"$last\"\n");
		const QString zip = dir.filePath("animation.zip");
		QHash<QString, QString> files;
		QList<QPair<QString, int>> frames;
		// Each extracted frame fits, but the list of all frames exceeds the limit.
		for (int i = 0; i < 24; ++i) {
			const QString name = QStringLiteral("frame-%1.png").arg(i);
			const QString file = dir.filePath(name);
			REQUIRE(QFile::copy("tests/resources/image_1x1.png", file));
			files.insert(file, name);
			frames.append(qMakePair(name, 60));
		}
		REQUIRE(createZip(zip, files));
		QSignalSpy logs(&Logger::getInstance(), &Logger::newLog);
		QString result;
		withSmallFileLimit([&]() { result = FFmpeg::convertUgoira(zip, frames, "gif"); });
		REQUIRE(result == zip);
		REQUIRE(QFile::exists(zip));
		REQUIRE_FALSE(QFile::exists(dir.filePath("ffmpeg.concat")));
		REQUIRE_FALSE(logs.isEmpty());
		REQUIRE(logs.last().first().toString().contains("Could not write temporary ffconcat file"));
	}


	TEST_CASE("Ugoira encoding uses the frame manifest and format-specific final duration")
	{
		QTemporaryDir dir;
		REQUIRE(dir.isValid());
		const auto path = qgetenv("PATH");
		const auto restore = qScopeGuard([path]() { qputenv("PATH", path); });
		const QString zip = dir.filePath("sample.zip");
		REQUIRE(createZip(zip, {{ "tests/resources/image_1x1.png", "one.png" }, { "tests/resources/image_200x200.png", "two.png" }}));
		const QList<QPair<QString, int>> frames { { "two.png", 73 }, { "one.png", 112 } };
		const QString format = GENERATE(QString("gif"), QString("apng"), QString("webm"), QString("mkv"), QString("webp"));
		CAPTURE(format);
		const QString target = dir.filePath("sample." + format);
		installTestEncoder(dir, "printf '%s\\n' \"$@\" > \"$last\"\n");
		const QString result = FFmpeg::convertUgoira(zip, frames, format);
		QFile concat(dir.filePath("ffmpeg.concat"));
		REQUIRE(concat.open(QIODevice::ReadOnly));
		const QByteArray manifest = concat.readAll();
		REQUIRE(manifest.startsWith("ffconcat version 1.0\nfile two.png\n"));
		if (format == "webp") {
			// The encoder returned text instead of WebP. Preserve the ZIP and discard the bad output.
			REQUIRE(manifest.count("duration 0.040") == 2);
			REQUIRE(result == zip);
			REQUIRE(QFile::exists(zip));
			REQUIRE_FALSE(QFile::exists(target));
			return;
		}
		REQUIRE(result == target);
		REQUIRE_FALSE(QFile::exists(zip));
		QFile output(target);
		REQUIRE(output.open(QIODevice::ReadOnly));
		const QByteArray args = output.readAll();
		REQUIRE(manifest.count("option framerate 1000") == 2);
		if (format == "gif") {
			REQUIRE(manifest.contains("duration 0.070\nfile one.png"));
			REQUIRE(manifest.endsWith("duration 0.120\n"));
			REQUIRE(args.contains("-final_delay\n12\n"));
		} else {
			REQUIRE(manifest.contains("duration 0.073\nfile one.png"));
			REQUIRE(manifest.endsWith("duration 0.112\n"));
			if (format == "apng") {
				REQUIRE(args.contains("-final_delay\n112/1000\n"));
			} else {
				REQUIRE(args.contains(format == "webm" ? "libvpx-vp9" : "copy"));
				REQUIRE(args.contains("NEXT_PTS-PTS"));
			}
		}
	}


	TEST_CASE("Retrying a ZIP publishes only a completed conversion")
	{
		setupSource("Danbooru (2.0)");
		setupSite("Danbooru (2.0)", "danbooru.donmai.us");
		const QScopedPointer<Profile> profile(makeProfile());
		Site *site = profile->getSites().value("danbooru.donmai.us");
		REQUIRE(site != nullptr);
		QTemporaryDir dir;
		REQUIRE(dir.isValid());
		const auto path = qgetenv("PATH");
		const auto restore = qScopeGuard([path]() { qputenv("PATH", path); });
		const QString zip = dir.filePath("animation.zip");
		const QString target = dir.filePath("animation.gif");
		REQUIRE(createZip(zip, {{ "tests/resources/image_1x1.png", "one.png" }}));
		const QVariantList frames { QVariantMap { { "delay", 55 } } };
		const QVariantMap timing { { "frames", frames } };
		auto image = ImageFactory::build(site, { { "id", "7331" }, { "file_url", "https://example.org/animation.zip" }, { "md5", getFileMd5(zip) } },
			{}, { { "ugoira_metadata", timing } }, profile.data());
		REQUIRE(image->ugoiraFrameInformation().size() == 1);
		auto *settings = profile->getSettings();
		settings->setValue("Save/ConvertUgoira", true);
		settings->setValue("Save/ConvertUgoiraFormat", "gif");
		settings->setValue("Save/ConvertUgoiraOverwrite", true);
		settings->setValue("Save/ConvertUgoiraDeleteOriginal", true);
		const QString mode = GENERATE(QString("new"), QString("replace"), QString("empty"), QString("blocked"), QString("failed"), QString("short write"), QString("shared sidecar"));
		CAPTURE(mode);
		if (mode == "shared sidecar") {
			// A successful retry must keep its animation even when writing metadata would affect a sibling.
			settings->setValue("source_1", "json");
			site->loadConfig();
			settings->setValue("Save/MetadataDatabase", true);
			settings->setValue("Save/MetadataExiftoolSidecar", "only");
			settings->setValue("Save/MetadataExiftoolSidecarNoExtension", true);
			settings->beginWriteArray("Save/MetadataExiftool");
			settings->setArrayIndex(0);
			settings->setValue("key", "XMP:Subject");
			settings->setValue("value", "javascript:'animation'");
			settings->endArray();
			REQUIRE(QFile::copy("tests/resources/image_1x1.png", dir.filePath("animation.png")));
		}
		if (mode != "new") {
			REQUIRE(QFile::copy("tests/resources/image_1x1.png", target));
		}
		if (mode == "blocked") {
			settings->setValue("tempPathOverride", zip);
		}
		QByteArray output = "printf converted > \"$last\"\n";
		if (mode == "empty") {
			output = ": > \"$last\"\n";
		} else if (mode == "failed") {
			output = "exit 1\n";
		} else if (mode == "short write") {
			// Supply a completed conversion larger than the file limit and Qt's write buffer.
			settings->setValue("tempPathOverride", dir.path());
			QFile encoded(dir.filePath("ffmpeg.output"));
			REQUIRE(encoded.open(QIODevice::WriteOnly));
			REQUIRE(encoded.write(QByteArray(65536, 'x')) == 65536);
			output = "mv \"$0.output\" \"$last\"\n";
		}
		installTestEncoder(dir, output);
		ImageDownloader downloader(profile.data(), image, QStringList { zip }, 1, true, false);
		QSignalSpy saved(&downloader, &ImageDownloader::saved);
		if (mode == "short write") {
			QSignalSpy logs(&Logger::getInstance(), &Logger::newLog);
			withSmallFileLimit([&]() { downloader.save(); });
			REQUIRE_FALSE(QFile::exists(dir.filePath("ffmpeg.output")));
			REQUIRE_FALSE(logs.isEmpty());
			REQUIRE(logs.last().first().toString().contains("Could not save converted ugoira"));
		} else {
			downloader.save();
		}
		REQUIRE(saved.size() == 1);
		const auto results = saved.first().at(1).value<QList<ImageSaveResult>>();
		REQUIRE(results.size() == 1);
		const bool success = mode == "new" || mode == "replace" || mode == "shared sidecar";
		if (mode == "shared sidecar") {
			REQUIRE_FALSE(QFile::exists(dir.filePath("animation.xmp")));
		}
		REQUIRE(results.first().result == (success ? Image::SaveResult::Saved : Image::SaveResult::Error));
		REQUIRE(QFile::exists(zip) == !success);
		QFile file(target);
		REQUIRE(file.open(QIODevice::ReadOnly));
		if (success) {
			REQUIRE(image->savePath() == target);
			REQUIRE(file.readAll() == "converted");
		} else {
			QFile previous("tests/resources/image_1x1.png");
			REQUIRE(previous.open(QIODevice::ReadOnly));
			REQUIRE(file.readAll() == previous.readAll());
		}
	}
#endif
