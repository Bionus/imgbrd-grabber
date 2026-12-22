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


TEST_CASE("Repair missing sidecars")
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
	const auto scan = [&]() {
		QPromise<QList<MissingSidecar>> promise;
		promise.start();
		findMissingSidecars(promise, profile->md5Database()->getAll(), dir.filePath("images"), { "png" }, omitExtension);
		promise.finish();
		REQUIRE(promise.future().resultCount() == 1);
		return promise.future().result();
	};
	const auto missing = scan();
	REQUIRE(missing.size() == 1);
	REQUIRE(missing.first().path == path);
	REQUIRE(missing.first().md5 == md5);

	QSettings *settings = profile->getSettings();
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
	REQUIRE(missing.first().repair(profile.data()) == MissingSidecar::Result::Skipped);
	REQUIRE_FALSE(QFile::exists(sidecar));

	if (Exiftool::version().isEmpty()) {
		SKIP("Exiftool is not installed");
	}
	MetadataDatabaseEntry entry;
	entry.md5 = md5;
	entry.website = "danbooru.donmai.us";
	entry.id = "123";
	entry.gallery = { "456", "Album", QDateTime::fromString("2025-01-01T00:15:00+09:00", Qt::ISODate), 3, 12 };
	entry.allTags = QStringList { "firsttag" };
	REQUIRE(profile->metadataDatabase()->save(entry));
	entry.website = "other.example";
	entry.gallery.name = "Unrelated";
	entry.allTags = QStringList { "secondtag" };
	REQUIRE(profile->metadataDatabase()->save(entry));

	// The sibling may be missing from the MD5 list or appear after the scan.
	const QString sibling = dir.filePath("images/subfolder/example.file.jpg");
	REQUIRE(QFile(sibling).open(QFile::WriteOnly));
	if (omitExtension) {
		REQUIRE(missing.first().repair(profile.data()) == MissingSidecar::Result::Skipped);
		REQUIRE_FALSE(QFile::exists(sidecar));
		REQUIRE(QFile::remove(sibling));
	}
	REQUIRE(missing.first().repair(profile.data()) == MissingSidecar::Result::Repaired);
	QFile xmp(sidecar);
	REQUIRE(xmp.open(QFile::ReadOnly));
	const QByteArray content = xmp.readAll();
	REQUIRE(content.contains("firsttag"));
	REQUIRE(content.contains("secondtag"));
	REQUIRE(content.contains("3x2"));
	REQUIRE(content.contains("Album 456 2025-01 003-012"));
	REQUIRE_FALSE(content.contains("Unrelated"));
	REQUIRE(scan().isEmpty());
	REQUIRE(missing.first().repair(profile.data()) == MissingSidecar::Result::Skipped);
	QFile media(path);
	REQUIRE(media.open(QFile::ReadOnly));
	REQUIRE(media.readAll() == original.data());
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
		QPromise<QList<MissingSidecar>> promise;
		promise.start();
		findMissingSidecars(promise, files, dir.path(), extensions, true);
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
	QPromise<QList<MissingSidecar>> promise;
	promise.start();
	findMissingSidecars(promise, {}, exists ? dir.path() : dir.filePath("missing"), {}, false);
	promise.finish();
	if (exists) {
		REQUIRE(promise.future().resultCount() == 1);
		REQUIRE(promise.future().result().isEmpty());
	} else {
		REQUIRE(promise.future().resultCount() == 0);
	}
}
