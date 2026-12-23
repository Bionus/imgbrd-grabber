#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include "catch.h"
#include "external/image-magick.h"


#ifdef Q_OS_UNIX
	TEST_CASE("ImageMagick only replaces the original after a successful single-file conversion")
	{
		QTemporaryDir dir;
		REQUIRE(dir.isValid());
		const QString source = dir.filePath("multiframe.gif");
		const QString target = dir.filePath("multiframe.png");
		REQUIRE(QFile::copy("tests/resources/image_1x1.png", source));
		const QByteArray path = qgetenv("PATH");
		const auto restore = qScopeGuard([&]() { qputenv("PATH", path); });
		const auto install = [&](const QByteArray &command) {
			QFile script(dir.filePath("magick"));
			REQUIRE(script.open(QIODevice::WriteOnly));
			const QByteArray body = "#!/bin/sh\n" + command + "\n";
			REQUIRE(script.write(body) == body.size());
			REQUIRE(script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
		};
		REQUIRE(qputenv("PATH", dir.path().toUtf8() + ":" + path));

		SECTION("Numbered frames do not make an older single output look new")
		{
			REQUIRE(QFile::copy(source, target));
			install("cp \"$1\" \"${2%.*}-0.png\"");
			REQUIRE(ImageMagick::convert(source, "png", false) == source);
			REQUIRE_FALSE(QFile::exists(dir.filePath("multiframe-0.png")));
			REQUIRE(ImageMagick::convert(source, "png", true) == source);
			REQUIRE(QFile::exists(dir.filePath("multiframe-0.png")));
			REQUIRE(QFile::exists(target));
			REQUIRE(QFile::exists(source));
		}

		SECTION("An interrupted conversion cleans up its own partial file")
		{
			install("echo partial > \"$2\"\nexit 1");
			REQUIRE(ImageMagick::convert(source, "png") == source);
			REQUIRE_FALSE(QFile::exists(target));
			REQUIRE(QFile::exists(source));
		}

		SECTION("A single output replaces the source")
		{
			install("cp \"$1\" \"$2\"");
			REQUIRE(ImageMagick::convert(source, "png") == target);
			REQUIRE(QFileInfo(target).size() > 0);
			REQUIRE_FALSE(QFile::exists(source));
		}
	}
#endif
