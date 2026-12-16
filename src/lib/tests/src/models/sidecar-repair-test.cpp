#include <QDir>
#include <QFile>
#include <QFuture>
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
	const QString path = dir.filePath("images/subfolder/example.file.mp4");
	const QString md5 = "1bc29b36f623ba82aaf6724fd3b16718";
	const auto addFile = [&](const QString &file) {
		QFile media(file);
		REQUIRE(media.open(QFile::WriteOnly));
		REQUIRE(media.write("m") == 1);
		profile->addMd5(md5, QDir::toNativeSeparators(file));
	};
	addFile(path);
	addFile(dir.filePath("images/ignored.jpg"));
	addFile(dir.filePath("outside.mp4"));
	profile->addMd5(md5, dir.filePath("images/deleted.mp4"));

	const bool omitExtension = GENERATE(true, false);
	const QString sidecar = Exiftool::sidecarPath(path, omitExtension);
	const auto scan = [&]() {
		QPromise<QList<MissingSidecar>> promise;
		promise.start();
		findMissingSidecars(promise, profile->md5Database()->getAll(), dir.filePath("images"), { "mp4" }, omitExtension);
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
	entry.allTags = QStringList { "firsttag" };
	REQUIRE(profile->metadataDatabase()->save(entry));
	entry.website = "other.example";
	entry.allTags = QStringList { "secondtag" };
	REQUIRE(profile->metadataDatabase()->save(entry));

	REQUIRE(missing.first().repair(profile.data()) == MissingSidecar::Result::Repaired);
	QFile xmp(sidecar);
	REQUIRE(xmp.open(QFile::ReadOnly));
	const QByteArray content = xmp.readAll();
	REQUIRE(content.contains("firsttag"));
	REQUIRE(content.contains("secondtag"));
	REQUIRE(scan().isEmpty());
	REQUIRE(missing.first().repair(profile.data()) == MissingSidecar::Result::Skipped);
	QFile media(path);
	REQUIRE(media.open(QFile::ReadOnly));
	REQUIRE(media.readAll() == "m");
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
