#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFuture>
#include <QImage>
#include <QScopedPointer>
#include <QSettings>
#include <QTemporaryDir>
#include "external/exiftool.h"
#include "models/md5-database/md5-database.h"
#include "models/metadata-database/metadata-database.h"
#include "models/profile.h"
#include "models/sidecar-repair.h"
#include "catch.h"
#include "source-helpers.h"


TEST_CASE("Repair and refresh sidecars under the configured name")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");
	const QScopedPointer<Profile> profile(makeProfile());
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	REQUIRE(QDir(dir.path()).mkpath("images/subfolder"));
	const QString path = dir.filePath("images/subfolder/example.file.png");
	QImage image(3, 2, QImage::Format_RGB32);
	image.fill(Qt::white);
	QBuffer original;
	REQUIRE(original.open(QIODevice::WriteOnly));
	REQUIRE(image.save(&original, "PNG"));
	const QString md5 = "1bc29b36f623ba82aaf6724fd3b16718";
	const auto addFile = [&](const QString &file) {
		QFile media(file);
		REQUIRE(media.open(QFile::WriteOnly));
		REQUIRE(media.write(original.data()) == original.size());
		profile->addMd5(md5, QDir::toNativeSeparators(file));
	};
	addFile(path);
	addFile(dir.filePath("images/ignored.jpg"));
	addFile(dir.filePath("outside.png"));
	profile->addMd5(md5, dir.filePath("images/deleted.png"));

	const bool omitExtension = GENERATE(true, false);
	const QString sidecar = Exiftool::sidecarPath(path, omitExtension);
	const bool empty = GENERATE(true, false);
	CAPTURE(omitExtension, empty);
	if (empty) {
		REQUIRE(QFile(sidecar).open(QFile::WriteOnly));
	}
	const auto scan = [&](bool updateExisting = false) {
		QPromise<QList<SidecarRepair>> promise;
		promise.start();
		findSidecarsToRepair(promise, profile->md5Database()->getAll(), dir.filePath("images"), { "png" }, omitExtension, updateExisting);
		promise.finish();
		REQUIRE(promise.future().resultCount() == 1);
		return promise.future().result();
	};
	const auto missing = scan();
	REQUIRE(missing.size() == 1);
	REQUIRE(missing.first().path == path);
	REQUIRE(missing.first().md5 == md5);

	QSettings *settings = profile->getSettings();
	settings->setValue("Save/MetadataDatabase", false);
	REQUIRE(missing.first().repair(profile.data()) == SidecarRepair::Result::Skipped);
	settings->setValue("Save/MetadataDatabase", true);
	settings->setValue("Save/MetadataExiftoolSidecar", "only");
	settings->setValue("Save/MetadataExiftoolSidecarNoExtension", omitExtension);
	settings->setValue("tempPathOverride", dir.path());
	settings->beginWriteArray("Save/MetadataExiftool");
	settings->setArrayIndex(0);
	settings->setValue("key", "XMP:Subject");
	settings->setValue("value", "%merged_all:separator=;%");
	settings->setArrayIndex(1);
	settings->setValue("key", "XMP:Description");
	settings->setValue("value", "javascript:width + 'x' + height");
	settings->setArrayIndex(2);
	settings->setValue("key", "XMP:Title");
	settings->setValue("value", "%gallery.name% %gallery.id% %gallery.date:format=yyyy-MM% %gallery.position:length=3%-%gallery.count:length=3%");
	settings->endArray();
	REQUIRE(missing.first().repair(profile.data()) == SidecarRepair::Result::Skipped);
	REQUIRE(QFile::exists(sidecar) == empty);

	if (Exiftool::version().isEmpty()) {
		SKIP("Exiftool is not installed");
	}
	MetadataDatabaseEntry entry;
	entry.md5 = md5;
	entry.website = "danbooru.donmai.us";
	entry.id = "123";
	entry.gallery = { "456", "Album", QDateTime::fromString("2025-01-01T00:15:00+09:00", Qt::ISODate), 3, 12 };
	entry.allTags = QStringList { "firsttag" };
	entry.tags["artist"] = entry.allTags;
	entry.date = QDateTime::currentDateTimeUtc();
	REQUIRE(profile->metadataDatabase()->save(entry));
	entry.website = "other.example";
	entry.gallery.name = "Unrelated";
	entry.allTags = QStringList { "secondtag" };
	REQUIRE(profile->metadataDatabase()->save(entry));

	// The sibling may be missing from the MD5 list or appear after the scan.
	const QString sibling = dir.filePath("images/subfolder/example.file.jpg");
	REQUIRE(QFile(sibling).open(QFile::WriteOnly));
	if (omitExtension) {
		REQUIRE(missing.first().repair(profile.data()) == SidecarRepair::Result::Skipped);
		REQUIRE(QFile::exists(sidecar) == empty);
		REQUIRE(QFile::remove(sibling));
	}
	REQUIRE(missing.first().repair(profile.data()) == SidecarRepair::Result::Repaired);
	QFile xmp(sidecar);
	REQUIRE(xmp.open(QFile::ReadOnly));
	const QByteArray content = xmp.readAll();
	xmp.close();
	REQUIRE(content.contains("firsttag"));
	REQUIRE(content.contains("secondtag"));
	REQUIRE(content.contains("3x2"));
	REQUIRE(content.contains("Album 456 2025-01 003-012"));
	REQUIRE_FALSE(content.contains("Unrelated"));
	REQUIRE(scan().isEmpty());
	REQUIRE(missing.first().repair(profile.data()) == SidecarRepair::Result::Skipped);
	if (!omitExtension) {
		REQUIRE(QFile::remove(sibling));
	}

	// A manual refresh uses the current templates even for a newly created XMP.
	settings->setValue("Save/MetadataUpdateExisting", false);
	settings->beginWriteArray("Save/MetadataExiftool");
	settings->setArrayIndex(0);
	settings->setValue("key", "XMP:Description");
	settings->setValue("value", "refreshed %id%");
	settings->endArray();
	const auto mediaDate = QFileInfo(path).lastModified();
	const QString alternate = Exiftool::sidecarPath(path, !omitExtension);
	REQUIRE(QFile::rename(sidecar, alternate));
	const auto rename = scan();
	REQUIRE(rename.size() == 1);
	REQUIRE(rename.first().renameFrom == QDir::fromNativeSeparators(alternate));
	REQUIRE_FALSE(QFile::exists(sidecar));

	// Either rename and refresh in one operation, or rename first and
	// then refresh with a second XMP present.
	const bool bothExist = GENERATE(true, false);
	CAPTURE(bothExist);
	if (bothExist) {
		// Recheck both the media and XMP names after confirmation.
		REQUIRE(QFile(sibling).open(QFile::WriteOnly));
		REQUIRE(rename.first().repair(profile.data()) == SidecarRepair::Result::Skipped);
		REQUIRE(QFile::remove(sibling));
		REQUIRE(QFile::copy(alternate, sidecar));
		REQUIRE(rename.first().repair(profile.data()) == SidecarRepair::Result::Skipped);
		REQUIRE(QFile::exists(alternate));
		REQUIRE(QFile::remove(sidecar));
		REQUIRE(QFile::rename(alternate, alternate + ".saved"));
		REQUIRE(rename.first().repair(profile.data()) == SidecarRepair::Result::Skipped);
		REQUIRE(QFile::rename(alternate + ".saved", alternate));
		REQUIRE(rename.first().repair(profile.data()) == SidecarRepair::Result::Repaired);
		REQUIRE_FALSE(QFile::exists(alternate));
		REQUIRE(xmp.open(QFile::ReadOnly));
		REQUIRE(xmp.readAll() == content);
		xmp.close();
		REQUIRE(QFile::copy(sidecar, alternate));
		REQUIRE(scan().isEmpty());
	}

	const auto refresh = scan(true);
	REQUIRE(refresh.size() == 1);
	REQUIRE(refresh.first().path == path);
	REQUIRE(refresh.first().renameFrom.isEmpty() == bothExist);
	REQUIRE(refresh.first().repair(profile.data()) == SidecarRepair::Result::Repaired);
	REQUIRE(QFile::exists(alternate) == bothExist);
	if (bothExist) {
		QFile other(alternate);
		REQUIRE(other.open(QFile::ReadOnly));
		REQUIRE(other.readAll() == content);
	}
	REQUIRE(xmp.open(QFile::ReadOnly));
	const QByteArray updated = xmp.readAll();
	REQUIRE(updated.contains("refreshed 123"));
	REQUIRE_FALSE(updated.contains("3x2"));
	REQUIRE(updated.contains("firsttag"));
	REQUIRE(updated.contains("secondtag"));
	REQUIRE_FALSE(QFile::exists(sidecar + "_original"));
	REQUIRE(QFileInfo(path).lastModified() == mediaDate);
	QFile media(path);
	REQUIRE(media.open(QFile::ReadOnly));
	REQUIRE(media.readAll() == original.data());

	#ifdef Q_OS_LINUX
		if (!omitExtension && !empty && !bothExist) {
			// Only the new name exceeds the 255-byte filename limit.
			const QString stem = dir.filePath("images/" + QString(250, 'a'));
			addFile(stem + ".png");
			REQUIRE(QFile::copy(sidecar, stem + ".xmp"));
			const auto tooLong = scan();
			REQUIRE(tooLong.size() == 1);
			REQUIRE(tooLong.first().repair(profile.data()) == SidecarRepair::Result::Failed);
			REQUIRE(QFileInfo(stem + ".xmp").size() == updated.size());
		}
	#endif
}

TEST_CASE("Sidecar scans can be canceled and ignore stale or unrelated files")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QString path = dir.filePath("example.file.png");
	const QString md5 = "1bc29b36f623ba82aaf6724fd3b16718";
	REQUIRE(QFile(path).open(QFile::WriteOnly));

	SECTION("Unfiltered sibling checks ignore XMP backups and unrelated names")
	{
		REQUIRE(QFile(dir.filePath("unrelated.jpg")).open(QFile::WriteOnly));
		REQUIRE(QFile(dir.filePath("example.file.xmp_original")).open(QFile::WriteOnly));
		REQUIRE_FALSE(hasSharedSidecar(path, {}));
		REQUIRE(QFile(dir.filePath("example.file.tiff")).open(QFile::WriteOnly));
		REQUIRE(hasSharedSidecar(path, {}));
	}

	SECTION("A canceled scan publishes no partial list")
	{
		QPromise<QList<SidecarRepair>> promise;
		promise.start();
		auto future = promise.future();
		SECTION("Before selecting candidates")
		{
			future.cancel();
			findSidecarsToRepair(promise, { { md5, path } }, dir.path(), {}, true);
		}

		SECTION("After selecting candidates, before listing their directories")
		{
			const QMap<QString, SidecarRepair> candidates { { Exiftool::sidecarPath(path, true), { path, md5, false, {} } } };
			future.cancel();
			checkSidecarCandidates(promise, candidates, true, {});
			REQUIRE(future.progressValue() == 0);
		}

		promise.finish();
		REQUIRE(future.resultCount() == 0);
	}

	SECTION("Stale paths sharing a sidecar do not hide a surviving file")
	{
		QMultiHash<QString, QString> files;
		files.insert(md5, path);
		files.insert(md5, dir.filePath("example.file.gif"));
		files.insert(md5, dir.filePath("example.file.jpg"));
		QPromise<QList<SidecarRepair>> promise;
		promise.start();
		findSidecarsToRepair(promise, files, dir.path(), {}, true);
		promise.finish();
		const auto result = promise.future().result();
		REQUIRE(result.size() == 1);
		REQUIRE(result.first().path == path);
	}

	SECTION("Updating existing sidecars still excludes directories and symbolic links")
	{
		const QString xmp = Exiftool::sidecarPath(path, true);
		SECTION("Directory")
		{
			REQUIRE(QDir().mkdir(xmp));
		}
		#ifdef Q_OS_UNIX
			SECTION("Symbolic link")
			{
				REQUIRE(QFile::link(path, xmp));
			}
		#endif
		QPromise<QList<SidecarRepair>> promise;
		promise.start();
		findSidecarsToRepair(promise, { { md5, path } }, dir.path(), {}, true, true);
		promise.finish();
		REQUIRE(promise.future().result().isEmpty());
	}
}

TEST_CASE("Sidecar renames require a unique owner for both names")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QString path = dir.filePath("photo.jpg");
	const bool omitExtension = GENERATE(true, false);
	const QString alternate = Exiftool::sidecarPath(path, !omitExtension);
	const QString target = Exiftool::sidecarPath(path, omitExtension);
	REQUIRE(QFile(path).open(QFile::WriteOnly));
	REQUIRE(QFile(alternate).open(QFile::WriteOnly));
	const auto scan = [&]() {
		QPromise<QList<SidecarRepair>> promise;
		promise.start();
		findSidecarsToRepair(promise, { { "md5", path } }, dir.path(), { "jpg" }, omitExtension, true);
		promise.finish();
		const auto result = promise.future().result();
		REQUIRE(result.size() == 1);
		return result.first();
	};
	SECTION("An empty alternate can be renamed and rebuilt")
	{
		REQUIRE(scan().renameFrom == QDir::fromNativeSeparators(alternate));
		REQUIRE_FALSE(QFile::exists(target));
		REQUIRE(QFile(target).open(QFile::WriteOnly));
		REQUIRE(scan().renameFrom.isEmpty());
		REQUIRE(scan().md5 == "md5");
	}
	SECTION("Unregistered media can share either name even with another extension filter")
	{
		const QString sibling = GENERATE("photo.png", "photo.jpg.png");
		REQUIRE(QFile(dir.filePath(sibling)).open(QFile::WriteOnly));
		REQUIRE(scan().renameFrom.isEmpty());
		REQUIRE(scan().md5.isEmpty());
		REQUIRE_FALSE(QFile::exists(target));
	}
	REQUIRE(QFile::exists(alternate));
}

TEST_CASE("A shared XMP name is ambiguous only while both media files exist")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QString jpg = dir.filePath("photo.jpg");
	#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
		const QString png = dir.filePath("Photo.png");
	#else
		const QString png = dir.filePath("photo.png");
	#endif
	REQUIRE(QFile(jpg).open(QFile::WriteOnly));
	REQUIRE(QFile(png).open(QFile::WriteOnly));
	const QStringList extensions { "jpg", "png" };
	const QMultiHash<QString, QString> files { { "first", jpg }, { "second", png } };
	const auto scan = [&]() {
		QPromise<QList<SidecarRepair>> promise;
		promise.start();
		findSidecarsToRepair(promise, files, dir.path(), extensions, true);
		promise.finish();
		return promise.future().result();
	};
	REQUIRE(hasSharedSidecar(jpg, extensions));
	const auto shared = scan();
	REQUIRE(shared.size() == 1);
	REQUIRE(shared.first().md5.isEmpty());

	REQUIRE(QFile::remove(png));
	REQUIRE_FALSE(hasSharedSidecar(jpg, extensions));
	const auto remaining = scan();
	REQUIRE(remaining.size() == 1);
	REQUIRE(remaining.first().md5 == "first");

	// Companion files only count when their extensions are enabled.
	REQUIRE(QFile(dir.filePath("photo.xmp")).open(QFile::WriteOnly));
	REQUIRE(QFile(dir.filePath("photo.txt")).open(QFile::WriteOnly));
	REQUIRE(QFile(dir.filePath("photo.zip")).open(QFile::WriteOnly));
	REQUIRE_FALSE(hasSharedSidecar(jpg, extensions));
	REQUIRE(hasSharedSidecar(jpg, { "jpg", "zip" }));
}

TEST_CASE("Sidecar scans distinguish a missing folder from an empty folder")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const bool exists = GENERATE(true, false);
	QPromise<QList<SidecarRepair>> promise;
	promise.start();
	findSidecarsToRepair(promise, {}, exists ? dir.path() : dir.filePath("missing"), {}, false);
	promise.finish();
	if (exists) {
		REQUIRE(promise.future().resultCount() == 1);
		REQUIRE(promise.future().result().isEmpty());
	} else {
		REQUIRE(promise.future().resultCount() == 0);
	}
}
