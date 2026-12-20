#include <QDir>
#include <QFile>
#include <QProcess>
#include <QScopedPointer>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include "external/ffmpeg.h"
#include "models/image.h"
#include "models/image-factory.h"
#include "models/profile.h"
#include "models/site.h"
#include "catch.h"
#include "source-helpers.h"


TEST_CASE("A failed WEBM remux only retries when conversion is enabled")
{
	if (QStandardPaths::findExecutable("ffmpeg").isEmpty() || QStandardPaths::findExecutable("ffprobe").isEmpty()) {
		SKIP("FFmpeg and FFprobe are required");
	}
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QString source = dir.filePath("sample.webm");
	const QString target = dir.filePath("sample.mp4");
	// VP9 passes the remux check, but MP4 cannot copy the mu-law audio stream.
	const QStringList args {
		"-nostdin", "-loglevel", "error", "-f", "lavfi", "-i", "color=red:s=64x64:r=10",
		"-f", "lavfi", "-i", "sine=sample_rate=8000", "-t", "0.3",
		"-c:v", "libvpx-vp9", "-c:a", "pcm_mulaw", "-f", "matroska", source
	};
	if (QProcess::execute("ffmpeg", args) != 0) {
		SKIP("FFmpeg cannot generate the VP9 test video");
	}
	REQUIRE(FFmpeg::getVideoCodec(source) == "vp9");

	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");
	const QScopedPointer<Profile> profile(makeProfile());
	Site *site = profile->getSites().value("danbooru.donmai.us");
	REQUIRE(site != nullptr);
	QMap<QString, QString> details {
		{ "id", "7331" },
		{ "file_url", "https://test.com/img/sample.webm" },
	};
	auto img = ImageFactory::build(site, details, profile.data());
	REQUIRE(img->extension() == "webm");
	auto *settings = profile->getSettings();
	settings->setValue("Save/headerDetection", false);
	settings->setValue("Save/FFmpegRemuxWebmToMp4", true);
	settings->setValue("Save/FFmpegConvertWebmToMp4", false);
	settings->setValue("Save/FFmpegConvertOverwrite", false);
	const auto save = [&]() {
		img->postSave(source, Image::Size::Full, Image::SaveResult::Saved, false, false, 1);
		return img->savePath();
	};

	REQUIRE(QDir::fromNativeSeparators(save()) == source);
	REQUIRE(QFile::exists(source));
	REQUIRE_FALSE(QFile::exists(target));

	settings->setValue("Save/FFmpegConvertWebmToMp4", true);
	REQUIRE(QDir::fromNativeSeparators(save()) == target);
	REQUIRE_FALSE(QFile::exists(source));
	REQUIRE_FALSE(FFmpeg::getVideoCodec(target).isEmpty());
}
