#include <QFile>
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

	SECTION("Ugoira ZIPs must contain only top-level files")
	{
		const QString filePath = "tests/resources/test.zip";
		REQUIRE(createZip(filePath, {{ "tests/resources/image_1x1.png", "frames/000000.png" }}));
		REQUIRE_FALSE(unzipFile(filePath, "tests/resources/unzip-dir", true));
		REQUIRE_FALSE(QFile::exists("tests/resources/unzip-dir/frames/000000.png"));
	}
}
