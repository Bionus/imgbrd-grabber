#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <vendor/miniz.h>
#include "catch.h"
#include "raii-helpers.h"
#include "utils/zip.h"


TEST_CASE("Zip")
{
	FileDeleter removeFile("tests/resources/test.zip", true);
	DirectoryDeleter removeDir("tests/resources/unzip-dir");

	SECTION("Create zip and unzip")
	{
		const QString filePath = "tests/resources/test.zip";
		const QHash<QString, QString> files = {
			{ "tests/resources/image_1x1.png", "1x1.png" },
			{ "tests/resources/image_200x200.png", "200x200.png" },
		};

		// Create ZIP
		REQUIRE(createZip(filePath, files));
		REQUIRE(QFile::exists(filePath));

		// Unzip
		REQUIRE(unzipFile(filePath, "tests/resources/unzip-dir"));
		REQUIRE(QFile::exists("tests/resources/unzip-dir/1x1.png"));
		REQUIRE(QFile::exists("tests/resources/unzip-dir/200x200.png"));
	}

	SECTION("Extract explicit directories and report a blocked output file")
	{
		QTemporaryDir dir;
		REQUIRE(dir.isValid());
		const QString archive = dir.filePath("sample.zip");
		mz_zip_archive zip = {};
		REQUIRE(mz_zip_writer_init_file(&zip, archive.toStdString().c_str(), 0));
		REQUIRE(mz_zip_writer_add_mem(&zip, "frames/", nullptr, 0, 0));
		REQUIRE(mz_zip_writer_add_mem(&zip, "frames/frame.png", "data", 4, 0));
		REQUIRE(mz_zip_writer_finalize_archive(&zip));
		REQUIRE(mz_zip_writer_end(&zip));
		REQUIRE(unzipFile(archive, dir.path()));
		REQUIRE(QFile::remove(dir.filePath("frames/frame.png")));
		REQUIRE(QDir(dir.path()).mkdir("frames/frame.png"));
		REQUIRE_FALSE(unzipFile(archive, dir.path()));
	}

	SECTION("Ugoira ZIPs must contain only top-level files")
	{
		const QString filePath = "tests/resources/test.zip";
		REQUIRE(createZip(filePath, {{ "tests/resources/image_1x1.png", "frames/000000.png" }}));
		REQUIRE_FALSE(unzipFile(filePath, "tests/resources/unzip-dir", true));
		REQUIRE_FALSE(QFile::exists("tests/resources/unzip-dir/frames/000000.png"));
	}
}
