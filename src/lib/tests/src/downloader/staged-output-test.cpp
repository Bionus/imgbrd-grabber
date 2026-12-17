#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QScopedPointer>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include "catch.h"
#include "custom-network-access-manager.h"
#include "downloader/image-downloader.h"
#include "models/image.h"
#include "models/image-factory.h"
#include "models/profile.h"
#include "models/site.h"
#include "source-helpers.h"


TEST_CASE("Staged downloads handle competing files and partial failures")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");
	const QScopedPointer<Profile> profile(makeProfile());
	Site *site = profile->getSites().value("danbooru.donmai.us");
	REQUIRE(site != nullptr);
	QTemporaryDir work;
	QTemporaryDir dest;
	REQUIRE(work.isValid());
	REQUIRE(dest.isValid());
	auto *settings = profile->getSettings();
	settings->setValue("tempPathOverride", work.path());
	settings->setValue("Save/headerDetection", false);
	const QString first = QDir::toNativeSeparators(dest.filePath("first.jpg"));
	const QString second = QDir::toNativeSeparators(dest.filePath("second.jpg"));
	const QString png = dest.filePath("first.png");
	const QString fixture = "tests/resources/image_1x1.png";
	const auto image = ImageFactory::build(site, { { "id", "7331" }, { "file_url", "https://example.org/first.jpg" } }, profile.data());
	const auto save = [&](const QStringList &paths, bool force = false) {
		ImageDownloader downloader(profile.data(), image, paths, 1, true, false, nullptr, false, force);
		QSignalSpy spy(&downloader, &ImageDownloader::saved);
		CustomNetworkAccessManager::NextFiles.enqueue(fixture);
		downloader.save();
		if (spy.isEmpty()) {
			REQUIRE(spy.wait());
		}
		REQUIRE(CustomNetworkAccessManager::NextFiles.isEmpty());
		REQUIRE(QDir(work.path()).isEmpty());
		const auto results = spy.first().at(1).value<QList<ImageSaveResult>>();
		REQUIRE(results.size() == paths.size());
		return results;
	};

	SECTION("An existing file survives even when the download was forced")
	{
		REQUIRE(QFile::copy("tests/resources/image_200x200.png", first));
		const auto size = QFileInfo(first).size();
		const auto result = save({ first }, true);
		REQUIRE(result.first().result == Image::SaveResult::AlreadyExistsDisk);
		REQUIRE(QFileInfo(first).size() == size);
	}

	SECTION("A changed extension applies to each destination without overwriting the second")
	{
		settings->setValue("Save/headerDetection", true);
		const QString other = dest.filePath("second.png");
		REQUIRE(QFile::copy("tests/resources/image_200x200.png", other));
		const auto size = QFileInfo(other).size();
		const auto result = save({ first, second });
		REQUIRE(result.first().result == Image::SaveResult::Saved);
		REQUIRE(QFile::exists(png));
		REQUIRE(result.last().result == Image::SaveResult::AlreadyExistsDisk);
		REQUIRE(QFileInfo(other).size() == size);
	}

	SECTION("Failure to create one parent does not block the other destination")
	{
		REQUIRE(QFile::copy(fixture, first));
		const auto result = save({ first + QDir::separator() + "child.jpg", second });
		REQUIRE(result.first().result == Image::SaveResult::Error);
		REQUIRE(result.last().result == Image::SaveResult::Saved);
		REQUIRE(QFile::exists(second));
	}

	#ifdef Q_OS_UNIX
		SECTION("An overlong staging name fails before publication")
		{
			const auto result = save({ dest.filePath(QString(300, 'x') + ".jpg") });
			REQUIRE(result.first().result == Image::SaveResult::Error);
			REQUIRE(QDir(dest.path()).isEmpty());
		}

		SECTION("A failure at the second destination preserves the first")
		{
			const auto result = save({ first, dest.filePath(QString(300, 'x') + ".jpg") });
			REQUIRE(result.first().result == Image::SaveResult::Saved);
			REQUIRE(result.last().result == Image::SaveResult::Error);
			REQUIRE(QFile::exists(first));
		}

		SECTION("Link mode uses the first published file")
		{
			settings->setValue("Save/multiple_files", "link");
			const auto result = save({ first, second });
			REQUIRE(result.last().result == Image::SaveResult::Saved);
			REQUIRE(QFileInfo(second).symLinkTarget() == first);
		}

		SECTION("An existing directory blocks replacing a converted image")
		{
			const auto path = qgetenv("PATH");
			const auto restore = qScopeGuard([path]() { qputenv("PATH", path); });
			QFile converter(dest.filePath("magick"));
			REQUIRE(converter.open(QIODevice::WriteOnly));
			converter.write("#!/bin/sh\ncp \"$1\" \"$2\"\n");
			converter.close();
			REQUIRE(converter.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
			REQUIRE(qputenv("PATH", dest.path().toUtf8() + ":" + path));
			settings->setValue("Save/ImageConversion/JPG/to", "png");
			settings->setValue("Save/ImageConversionOverwrite", true);
			REQUIRE(QDir().mkdir(png));
			const auto result = save({ first });
			REQUIRE(result.first().result == Image::SaveResult::Error);
			REQUIRE(QFileInfo(png).isDir());
		}
	#endif
}


TEST_CASE("Staged conversion checks the destination before rewriting the working file")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");
	const QScopedPointer<Profile> profile(makeProfile());
	auto *site = profile->getSites().value("danbooru.donmai.us");
	REQUIRE(site != nullptr);
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	auto *settings = profile->getSettings();
	settings->setValue("Save/headerDetection", false);
	const QString ext = GENERATE(QString("webm"), QString("jpg"), QString("zip"));
	const QString src = dir.filePath("work." + ext);
	const QString dest = dir.filePath("out." + ext);
	const auto img = ImageFactory::build(site, { { "id", "42" }, { "file_url", "https://example.org/work." + ext } }, profile.data());
	REQUIRE(QFile::copy("tests/resources/image_1x1.png", src));
	if (ext == "webm") {
		settings->setValue("Save/FFmpegConvertWebmToMp4", true);
		settings->setValue("Save/FFmpegConvertOverwrite", false);
		REQUIRE(QFile::copy(src, dir.filePath("out.mp4")));
	} else if (ext == "zip") {
		settings->setValue("Save/ConvertUgoira", true);
		settings->setValue("Save/ConvertUgoiraFormat", "gif");
	} else {
		REQUIRE(QFile::copy(src, dir.filePath("out.png")));
		settings->setValue("Save/headerDetection", true);
		REQUIRE(img->processFile(src, dest).path == src);
		settings->setValue("Save/headerDetection", false);
		settings->setValue("Save/ImageConversion/JPG/to", "png");
		settings->setValue("Save/ImageConversionOverwrite", false);
		REQUIRE(img->processFile(src, dest).path == src);
		// With the destination free, both backends must still respect a local collision.
		REQUIRE(QFile::remove(dir.filePath("out.png")));
		REQUIRE(QFile::copy(src, dir.filePath("work.png")));
		settings->setValue("Save/ImageConversion/JPG/backend", GENERATE(QString("ImageMagick"), QString("FFmpeg")));
	}
	REQUIRE(img->processFile(src, dest).path == src);
	REQUIRE(QFile::exists(src));
}
