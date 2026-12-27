#include <QDateTime>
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
#include "models/staged-metadata.h"
#include "source-helpers.h"
#include "tags/tag.h"
#include "utils/file-utils.h"


TEST_CASE("A sidecar replacement is closed and verified before either original changes")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QString media = dir.filePath("image.png");
	const QString sidecar = dir.filePath("image.xmp");
	REQUIRE(writeFile(media, "original"));
	REQUIRE(writeFile(sidecar, "original XMP"));
	QTemporaryDir work(dir.filePath("metadata-XXXXXX"));
	REQUIRE(work.isValid());
	const QString source = work.filePath("image.xmp");
	REQUIRE(writeFile(source, "updated XMP"));
	REQUIRE(writeFile(work.filePath("image.png"), "updated"));
	const auto contents = [](const QString &path) {
		QFile file(path);
		REQUIRE(file.open(QIODevice::ReadOnly));
		return file.readAll();
	};
	const auto staged = [&]() {
		return QDir(dir.path()).entryList({ "*.xmp.tmp" }, QDir::Files | QDir::Hidden);
	};

	const auto damage = GENERATE(QString("none"), QString("empty"), QString("same size"));
	CAPTURE(damage);
	{
		StagedMetadata output(work);
		REQUIRE(output.prepareMedia(work.filePath("image.png"), media));
		REQUIRE(output.prepareSidecar(source, sidecar, true));
		REQUIRE(staged().size() == 1);
		const QString replacement = dir.filePath(staged().first());
		// On Windows this rename also checks that the writer released its handle.
		REQUIRE(QFile::rename(replacement, replacement + ".check"));
		REQUIRE(QFile::rename(replacement + ".check", replacement));
		REQUIRE(contents(replacement) == "updated XMP");
		if (damage == "empty") {
			REQUIRE(QFile::resize(replacement, 0));
		} else if (damage == "same size") {
			REQUIRE(writeFile(replacement, "damaged XMP"));
			REQUIRE(QFileInfo(replacement).size() == QFileInfo(source).size());
		}
		bool replaced = false;
		REQUIRE(output.commit(replaced) == (damage == "none"));
		REQUIRE(replaced == (damage == "none"));
	}
	REQUIRE(staged().isEmpty());
	REQUIRE(work.autoRemove() == (damage == "none"));
	REQUIRE(contents(source) == "updated XMP");
	REQUIRE(contents(sidecar) == (damage == "none" ? "updated XMP" : "original XMP"));
	REQUIRE(contents(media) == (damage == "none" ? "updated" : "original"));
}

TEST_CASE("An empty sidecar stays recoverable until a verified replacement is ready")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	QTemporaryDir work(dir.filePath("metadata-XXXXXX"));
	REQUIRE(work.isValid());
	const QString source = work.filePath("image.xmp");
	const QString target = dir.filePath("image.xmp");
	REQUIRE(writeFile(target, ""));
	StagedMetadata output(work);

	SECTION("An empty working copy cannot replace the original")
	{
		REQUIRE(writeFile(source, ""));
		REQUIRE_FALSE(output.prepareSidecar(source, target, true));
		REQUIRE(QFile::exists(target));
		REQUIRE(QFileInfo(target).size() == 0);
	}

	SECTION("Another writer filled the empty file after staging")
	{
		REQUIRE(writeFile(source, "repaired XMP"));
		REQUIRE(output.prepareSidecar(source, target, true));
		REQUIRE(writeFile(target, "other XMP"));
		bool replaced = false;
		REQUIRE_FALSE(output.commit(replaced));
		QFile current(target);
		REQUIRE(current.open(QIODevice::ReadOnly));
		REQUIRE(current.readAll() == "other XMP");
	}

	SECTION("The destination rejects the final rename")
	{
		REQUIRE(writeFile(source, "repaired XMP"));
		REQUIRE(output.prepareSidecar(source, target, true));
		#ifdef Q_OS_WIN
			// A reader without delete sharing blocks replacement on Windows.
			QFile reader(target);
			REQUIRE(reader.open(QIODevice::ReadOnly));
		#else
			const QFile::Permissions permissions = QFile::permissions(dir.path());
			const auto restore = qScopeGuard([&]() { QFile::setPermissions(dir.path(), permissions); });
			REQUIRE(QFile::setPermissions(dir.path(), QFile::ReadOwner | QFile::ExeOwner));
			if (QFileInfo(dir.path()).isWritable()) {
				SKIP("Directory permissions do not prevent writes");
			}
		#endif
		bool replaced = false;
		REQUIRE_FALSE(output.commit(replaced));
		REQUIRE(QFile::exists(target));
		REQUIRE(QFileInfo(target).size() == 0);
	}
	REQUIRE_FALSE(work.autoRemove());
}

TEST_CASE("A published sidecar must match the working copy")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	QTemporaryDir work(dir.filePath("metadata-XXXXXX"));
	REQUIRE(work.isValid());
	const QString source = work.filePath("image.xmp");
	const QString target = dir.filePath("image.xmp");
	REQUIRE(writeFile(source, "first"));
	StagedMetadata output(work);
	REQUIRE(output.prepareSidecar(source, target, false));
	// Force a mismatch even though the no-overwrite rename succeeds.
	REQUIRE(writeFile(source, "later"));
	bool replaced = false;
	REQUIRE_FALSE(output.commit(replaced));
	REQUIRE_FALSE(replaced);
	REQUIRE(QFile::exists(target));
	REQUIRE_FALSE(work.autoRemove());
}

TEST_CASE("A failed metadata commit retains the working copies and reports which file changed")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QString media = dir.filePath("image.png");
	const QString sidecar = media + ".xmp";
	REQUIRE(writeFile(media, "original"));
	enum class Target
	{
		Media,
		ExistingSidecar,
		NewSidecar,
	};
	const auto blocked = GENERATE(Target::Media, Target::ExistingSidecar, Target::NewSidecar);
	CAPTURE(blocked);
	const bool replace = blocked != Target::NewSidecar;
	if (replace) {
		REQUIRE(writeFile(sidecar, "original XMP"));
	}

	QString workPath;
	{
		QTemporaryDir work(dir.filePath("metadata-XXXXXX"));
		REQUIRE(work.isValid());
		workPath = work.path();
		REQUIRE(writeFile(work.filePath("image.png"), "updated media"));
		REQUIRE(writeFile(work.filePath("image.png.xmp"), "updated XMP"));
		StagedMetadata output(work);
		REQUIRE(output.prepareMedia(work.filePath("image.png"), media));
		REQUIRE(output.prepareSidecar(work.filePath("image.png.xmp"), sidecar, replace));

		// Simulate a competing writer after the final check, before either rename.
		const QString target = blocked == Target::Media ? media : sidecar;
		if (replace) {
			REQUIRE(QFile::rename(target, target + ".old"));
			REQUIRE(QDir().mkdir(target));
		} else {
			REQUIRE(writeFile(sidecar, "other XMP"));
		}
		bool mediaReplaced = false;
		REQUIRE_FALSE(output.commit(mediaReplaced));
		REQUIRE(mediaReplaced == (blocked != Target::Media));
		if (replace) {
			REQUIRE(QFileInfo(target).isDir());
		}
	}
	const auto contents = [](const QString &path) {
		QFile file(path);
		REQUIRE(file.open(QIODevice::ReadOnly));
		return file.readAll();
	};
	REQUIRE(contents(workPath + "/image.png") == "updated media");
	REQUIRE(contents(workPath + "/image.png.xmp") == "updated XMP");
	if (blocked == Target::Media) {
		REQUIRE(contents(media + ".old") == "original");
		REQUIRE(contents(sidecar) == "original XMP");
	} else {
		REQUIRE(contents(media) == "updated media");
		if (replace) {
			REQUIRE(contents(sidecar + ".old") == "original XMP");
		} else {
			REQUIRE(contents(sidecar) == "other XMP");
		}
	}
}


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
		SECTION("Metadata writes that modify files during processing")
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

			SECTION("An embedded metadata write on a new download preserves its source date")
			{
				const QString download = dir.filePath("new.png");
				REQUIRE(QFile::copy(file, download));
				const auto date = QDateTime::currentDateTimeUtc().addDays(-10);
				auto dated = details;
				dated["date"] = date.toString(Qt::ISODate);
				const auto post = ImageFactory::build(site, dated, profile.data());
				settings->setValue("Save/fileDate", "source");
				settings->setValue("Save/MetadataExiftoolSidecar", "no");
				install("printf XMP >> \"$output\"");
				REQUIRE(post->postSave(download, Image::Size::Full, Image::SaveResult::Saved, false, false, 1).metadataWritten);
				REQUIRE(QFileInfo(download).size() == QFileInfo(file).size() + 3);
				REQUIRE(QFileInfo(download).lastModified().toSecsSinceEpoch() == date.toSecsSinceEpoch());
			}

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
