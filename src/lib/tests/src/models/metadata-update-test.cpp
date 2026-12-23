#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QScopedPointer>
#include <QSettings>
#include <QTemporaryDir>
#include "catch.h"
#include "downloader/image-downloader.h"
#include "external/exiftool.h"
#include "models/image.h"
#include "models/image-factory.h"
#include "models/metadata-database/metadata-database.h"
#include "models/profile.h"
#include "models/site.h"
#include "source-helpers.h"
#include "tags/tag.h"


TEST_CASE("Metadata updates protect the original file and its sidecar")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QScopedPointer<Profile> profile(makeProfile());
	auto *site = profile->getSites().value("danbooru.donmai.us");
	REQUIRE(site != nullptr);
	auto *settings = profile->getSettings();
	settings->setValue("tempPathOverride", dir.path());
	settings->setValue("Save/MetadataDatabase", true);
	settings->setValue("Save/MetadataUpdateExisting", true);
	settings->setValue("Save/MetadataExiftoolSidecar", "only");
	settings->beginWriteArray("Save/MetadataExiftool");
	settings->setArrayIndex(0);
	settings->setValue("key", "XMP:Subject");
	settings->setValue("value", "%id%");
	settings->endArray();

	const QString file = dir.filePath("image.png");
	const QString sidecar = Exiftool::sidecarPath(file, false);
	REQUIRE(QFile::copy("tests/resources/image_1x1.png", file));
	const QMap<QString, QString> details {
		{ "id", "42" }, { "file_url", "https://example.org/image.png" }, { "ext", "png" }
	};
	const auto image = ImageFactory::build(site, details, profile.data());

	SECTION("Idol tags share the model column")
	{
		image->setTags({ Tag("portrait", "idol") });
		const auto entry = image->metadataDatabaseEntry();
		REQUIRE(entry.tags.value("model") == QStringList("portrait"));
		REQUIRE(entry.allTags == QStringList("portrait"));
	}

	SECTION("Ignore missing files and disallowed extensions")
	{
		REQUIRE_FALSE(image->updateMetadata(dir.filePath("gone.png")));
		REQUIRE(image->onlySidecarPath(dir.filePath("other.bmp")).isEmpty());
	}

	SECTION("A sidecar created after scanning wins over repair")
	{
		REQUIRE(QFile::copy(file, sidecar));
		REQUIRE_FALSE(image->updateMetadata(file, true, true));
		REQUIRE(QFileInfo(sidecar).size() == QFileInfo(file).size());
	}

	SECTION("Skip shared sidecars when updating or processing a download")
	{
		settings->setValue("Save/MetadataExiftoolSidecarNoExtension", true);
		REQUIRE(QFile::copy(file, dir.filePath("image.jpg")));
		REQUIRE_FALSE(image->updateMetadata(file, true));
		settings->setValue("Save/MetadataExiftoolSidecar", "both");
		REQUIRE_FALSE(image->processFile(file).metadataWritten);
		REQUIRE_FALSE(QFile::exists(dir.filePath("image.xmp")));
	}

	SECTION("A directory in place of a sidecar prevents a staged update")
	{
		REQUIRE(QDir().mkdir(sidecar));
		REQUIRE_FALSE(image->updateMetadata(file, true));
		REQUIRE(QFileInfo(sidecar).isDir());
	}

	SECTION("An in-memory profile cannot resolve an absent hash or store gallery updates")
	{
		auto *memorySettings = new QSettings(dir.filePath("session.ini"), QSettings::IniFormat);
		Profile session(memorySettings, {});
		memorySettings->setValue("Save/MetadataDatabase", true);
		memorySettings->setValue("Save/MetadataUpdateExisting", true);
		auto post = ImageFactory::build(site, details, &session);
		post->restoreMetadataMd5(Image::Size::Full);
		REQUIRE(post->md5().isEmpty());
		REQUIRE(session.metadataDatabase() == nullptr);

		class Download : public ImageDownloader
		{
			public:
				using ImageDownloader::ImageDownloader;
				using ImageDownloader::fillMissingGallery;
				using ImageDownloader::shouldUpdateMetadata;
		};
		auto page = details;
		page["gallery_count"] = "1";
		page["md5"] = "1bc29b36f623ba82aaf6724fd3b16718";
		const auto item = ImageFactory::build(site, page, &session);
		Download download(&session, item, QStringList { file }, 1, false, false);
		REQUIRE_FALSE(download.shouldUpdateMetadata({ file }));
		download.fillMissingGallery({ file });
		REQUIRE_FALSE(QFile::exists(sidecar));

		Download thumbnail(profile.data(), image, QStringList { file }, 1, false, false);
		thumbnail.setSize(Image::Size::Thumbnail);
		REQUIRE_FALSE(thumbnail.shouldUpdateMetadata({ file }));
		thumbnail.setSize(Image::Size::Full);
		settings->setValue("Save/MetadataRefresh", true);
		const auto undated = ImageFactory::build(site, { { "file_url", "https://example.org/unknown.png" } }, profile.data());
		Download refresh(profile.data(), undated, QStringList { file }, 1, false, false);
		REQUIRE(refresh.shouldUpdateMetadata());
	}

	#ifdef Q_OS_UNIX
		SECTION("Staging rejects incomplete writes and concurrent edits")
		{
			const auto path = qgetenv("PATH");
			const auto restore = qScopeGuard([path]() { qputenv("PATH", path); });
			// Respond to the same numbered -execute commands as a persistent Exiftool process.
			const auto install = [&](const QByteArray &operation) {
				QFile script(dir.filePath("exiftool"));
				REQUIRE(script.open(QIODevice::WriteOnly));
				const QByteArray content = "#!/bin/sh\nwhile IFS= read -r line; do\n"
					"  case \"$line\" in\n"
					"    -execute*)\n" + operation + "\n"
					"      echo '1 image files updated'\n"
					"      echo \"{ready${line#-execute}}\"\n"
					"      ;;\n"
					"    False) exit 0 ;;\n"
					"    *) output=$line ;;\n"
					"  esac\ndone\n";
				REQUIRE(script.write(content) == content.size());
				REQUIRE(script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
				REQUIRE(qputenv("PATH", dir.path().toUtf8() + ":" + path));
			};

			SECTION("No sidecar was written")
			{
				install(":");
				REQUIRE_FALSE(image->updateMetadata(file, true, true));
			}

			SECTION("The writer truncated a working copy")
			{
				const bool media = GENERATE(true, false);
				settings->setValue("Save/MetadataExiftoolSidecar", media ? "no" : "only");
				install(": > \"$output\"");
				REQUIRE_FALSE(image->updateMetadata(file, true));
				REQUIRE(QDir(dir.path()).entryList({ "metadata-*" }, QDir::Dirs).size() == 1);
			}

			SECTION("A different program changed the destination while writing")
			{
				install("echo metadata > \"$output\"\necho edited > \"$0.original\"");
				const QString original = dir.filePath("exiftool.original");
				REQUIRE(QFile::copy(file, original));
				settings->setValue("Save/MetadataExiftoolExtensions", "original");
				REQUIRE_FALSE(image->updateMetadata(original, true));
				QFile edited(original);
				REQUIRE(edited.open(QIODevice::ReadOnly));
				REQUIRE(edited.readAll() == "edited\n");
				REQUIRE_FALSE(QFile::exists(original + ".xmp"));
			}

			REQUIRE_FALSE(QFile::exists(sidecar));
			REQUIRE(QFileInfo(file).size() == QFileInfo("tests/resources/image_1x1.png").size());
		}
	#endif
}
