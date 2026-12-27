#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonObject>
#include <QProcess>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include "custom-network-access-manager.h"
#include "downloader/image-downloader.h"
#include "external/exiftool.h"
#include "functions.h"
#include "models/filtering/blacklist.h"
#include "models/image.h"
#include "models/image-factory.h"
#include "models/metadata-database/metadata-database.h"
#include "models/profile.h"
#include "models/site.h"
#include "models/source.h"
#include "utils/zip.h"
#include "catch.h"
#include "source-helpers.h"


QSharedPointer<Image> createImage(Profile *profile, Site *site, bool noMd5 = false, const QDateTime &createdAt = QDateTime())
{
	QMap<QString, QString> details;
	if (!noMd5) {
		details["md5"] = "1bc29b36f623ba82aaf6724fd3b16718";
	}
	details["ext"] = "jpg";
	details["id"] = "7331";
	details["file_url"] = "https://test.com/img/oldfilename.jpg";
	details["sample_url"] = "https://test.com/sample/oldfilename.jpg";
	details["preview_url"] = "https://test.com/preview/oldfilename.jpg";
	details["page_url"] = "/posts/7331";
	details["tags"] = "tag1 tag2 tag3";
	if (createdAt.isValid()) {
		details["created_at"] = QString::number(createdAt.toSecsSinceEpoch());
	}

	return ImageFactory::build(site, details, profile);
}

void assertDownload(Profile *profile, QSharedPointer<Image> img, ImageDownloader *downloader, const QList<ImageSaveResult> &expected, bool shouldExist, bool onlyCheckValues = false, bool sampleFallback = false, bool remove = true)
{
	const bool oldSampleFallback = profile->getSettings()->value("Save/samplefallback", true).toBool();
	profile->getSettings()->setValue("Save/samplefallback", sampleFallback);

	qRegisterMetaType<QList<ImageSaveResult>>();
	QSignalSpy spy(downloader, SIGNAL(saved(QSharedPointer<Image>, QList<ImageSaveResult>)));
	QTimer::singleShot(1, downloader, SLOT(save()));
	REQUIRE(spy.wait());

	QList<QVariant> arguments = spy.takeFirst();
	auto out = arguments[0].value<QSharedPointer<Image>>();
	auto result = arguments[1].value<QList<ImageSaveResult>>();

	profile->getSettings()->setValue("Save/samplefallback", oldSampleFallback);

	REQUIRE(out == img);
	REQUIRE(result.count() == expected.count());
	for (int i = 0; i < result.count(); ++i) {
		if (!onlyCheckValues) {
			REQUIRE(result[i].path == expected[i].path);
		}
		REQUIRE(result[i].size == expected[i].size);
		REQUIRE(result[i].result == expected[i].result);
	}

	for (const ImageSaveResult &res : result) {
		QFile f(res.path);
		bool exists = f.exists();
		REQUIRE(exists == shouldExist);
		if (exists && remove) {
			f.remove();
		}
	}
}


TEST_CASE("The metadata database requests tags supplied only by the details endpoint")
{
	setupSource("Anime pictures");
	setupSite("Anime pictures", "anime-pictures.net");
	const QScopedPointer<Profile> profile(makeProfile());
	Site *site = profile->getSites().value("anime-pictures.net");
	REQUIRE(site != nullptr);
	site->setAutoLogin(false); // The queued responses are for the details endpoint.
	QSettings *settings = profile->getSettings();
	settings->setValue("Save/MetadataDatabase", true);
	settings->setValue("Save/MetadataUpdateExisting", true);
	settings->setValue("Save/MetadataRefresh", true);

	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	auto img = createImage(profile.data(), site, false, QDateTime::currentDateTime());
	img->setTags({});
	const QString dest = QDir::toNativeSeparators(dir.filePath("existing.jpg"));
	REQUIRE(QFile::copy("tests/resources/image_1x1.png", dest));
	profile->addMd5(img->md5(), dest);
	auto stored = img->metadataDatabaseEntry();
	stored.allTags = QStringList { "previous" };
	REQUIRE(profile->metadataDatabase()->save(stored));

	SECTION("Failed details can only skip a file that still exists")
	{
		const bool removed = GENERATE(false, true);
		CustomNetworkAccessManager::NextFiles.enqueue("404");
		ImageDownloader downloader(profile.data(), img, QStringList { dest }, 1, false, false, nullptr, false);
		QSignalSpy completed(&downloader, &ImageDownloader::saved);
		downloader.save();
		if (removed) {
			REQUIRE(QFile::remove(dest));
		}
		REQUIRE(completed.wait());
		const auto result = completed.first().at(1).value<QList<ImageSaveResult>>();
		REQUIRE(result.size() == 1);
		REQUIRE(result.first().result == (removed ? Image::SaveResult::DetailsLoadError : Image::SaveResult::AlreadyExistsDisk));
		REQUIRE(QFile::exists(dest) == !removed);
		const auto entries = profile->metadataDatabase()->get(img->md5());
		REQUIRE(entries.size() == 1);
		REQUIRE(entries.first().allTags == QStringList("previous"));
	}

	SECTION("A successful refresh replaces the previous tags")
	{
		// Save As can still copy local media after a failed details request.
		CustomNetworkAccessManager::NextFiles.enqueue("404");
		QSignalSpy spy(img.data(), &Image::finishedLoadingTags);
		img->loadDetails();
		REQUIRE(spy.wait());
		REQUIRE(spy.first().first().value<Image::LoadTagsResult>() == Image::LoadTagsResult::NetworkError);
		img->saveToMetadataDatabase();
		const auto previous = profile->metadataDatabase()->get(img->md5());
		REQUIRE(previous.size() == 1);
		REQUIRE(previous.first().allTags == QStringList("previous"));
		REQUIRE(img->token<QStringList>("merged_all") == QStringList("previous"));

		QFile details(dir.filePath("details.json"));
		REQUIRE(details.open(QFile::WriteOnly));
		REQUIRE(details.write(R"({"post":{"id":7331,"md5":"1bc29b36f623ba82aaf6724fd3b16718","ext":".jpg"},"tags":[{"tag":{"tag":"current","num":1,"type":2}}]})") > 0);
		details.close();
		CustomNetworkAccessManager::NextFiles.enqueue(details.fileName());

		ImageDownloader downloader(profile.data(), img, QStringList { dest }, 1, false, false, nullptr, false);
		assertDownload(profile.data(), img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true);
		const auto entries = profile->metadataDatabase()->get(img->md5());
		REQUIRE(entries.count() == 1);
		REQUIRE(entries.first().allTags == QStringList("current"));
	}
}

TEST_CASE("ImageDownloader")
{
	QDir("tests/resources/").mkdir("tmp");

	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");

	const QScopedPointer<Profile> pProfile(makeProfile());
	auto *profile = pProfile.data();
	profile->getSettings()->setValue("Save/headerDetection", false); // Necessary because the fake file is a PNG

	Site *site = profile->getSites().value("danbooru.donmai.us");
	REQUIRE(site != nullptr);

	QDir dir("tests/resources/tmp/");
	for (const QString &file : dir.entryList(QDir::Files)) {
		dir.remove(file);
	}

	SECTION("SuccessBasic")
	{
		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "out.jpg", "tests/resources/tmp", 1, false, false, nullptr, false, false);

		QList<ImageSaveResult> expected;
		expected.append({ QDir::toNativeSeparators("tests/resources/tmp/out.jpg"), Image::Size::Full, Image::SaveResult::Saved });

		assertDownload(profile, img, &downloader, expected, true);
	}

	SECTION("Ugoira conversion alone does not require the HTML post")
	{
		profile->getSettings()->setValue("Save/ConvertUgoira", true);
		QMap<QString, QString> details {
			{ "id", "7331" },
			{ "file_url", "https://test.com/img/animation.zip" },
			{ "page_url", "/unavailable" },
		};
		auto img = ImageFactory::build(site, details, profile);
		REQUIRE(site->detailsApi() != nullptr);

		// Reuse a local file and skip post-processing to test the request without running FFmpeg.
		img->setSavePath("tests/resources/image_1x1.png");
		const QString path = QDir::toNativeSeparators("tests/resources/tmp/out.zip");
		ImageDownloader downloader(profile, img, QStringList { path }, 1, false, false, nullptr, false, false, Image::Size::Full, false);
		assertDownload(profile, img, &downloader, {{ path, Image::Size::Full, Image::SaveResult::Saved }}, true);
		REQUIRE(img->ugoiraFrameInformation().size() == 2);
	}

	SECTION("A directory at the destination cannot be hashed as an existing image")
	{
		const QString folder = QDir::toNativeSeparators(dir.filePath("folder.jpg"));
		REQUIRE(QDir().mkpath(folder));
		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, QStringList { folder }, 1, true, false);
		assertDownload(profile, img, &downloader, {{ folder, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true, false, false, false);
		REQUIRE_FALSE(profile->md5Exists(img->md5()).contains(folder));
		REQUIRE(QDir().rmdir(folder));
	}

	SECTION("Existing ugoira ZIP")
	{
		auto *settings = profile->getSettings();
		settings->setValue("Save/ConvertUgoira", true);
		settings->setValue("Save/ConvertUgoiraDeleteOriginal", true);
		settings->setValue("Save/ConvertUgoiraOverwrite", true);
		settings->setValue("Save/ConvertUgoiraFormat", "apng");
		settings->setValue("Save/md5DuplicatesSameDir", "ignore");
		const QString zip = QDir::toNativeSeparators(dir.filePath("out.zip"));
		const QString target = QDir::toNativeSeparators(dir.filePath("out.apng"));
		REQUIRE(QFile::copy("tests/resources/image_1x1.png", zip));
		QMap<QString, QString> details {
			{ "id", "7331" },
			{ "file_url", "https://test.com/img/animation.zip" },
			{ "md5", "956ddde86fb5ce85218b21e2f49e5c50" },
		};
		auto img = ImageFactory::build(site, details, profile);
		profile->addMd5(img->md5(), zip);
		QSignalSpy detailsSpy(img.data(), &Image::finishedLoadingTags);
		ImageDownloader downloader(profile, img, QStringList { zip }, 1, true, false);

		SECTION("An API without frame timings leaves the ZIP available for a retry")
		{
			settings->setValue("source_1", "xml");
			site->loadConfig();
			REQUIRE(site->apiEndpoint("ugoira_details") == nullptr);
			assertDownload(profile, img, &downloader, {{ zip, Image::Size::Full, Image::SaveResult::Error }}, true, false, false, false);
			REQUIRE_FALSE(QFile::exists(target));
		}

		SECTION("Retry an existing target only when both overwrite and delete are enabled")
		{
			const bool overwrite = GENERATE(false, true);
			const bool removeZip = GENERATE(false, true);
			CAPTURE(overwrite, removeZip);
			settings->setValue("Save/ConvertUgoiraOverwrite", overwrite);
			settings->setValue("Save/ConvertUgoiraDeleteOriginal", removeZip);
			const QByteArray previous = "previous output";
			QFile output(target);
			REQUIRE(output.open(QFile::WriteOnly));
			REQUIRE(output.write(previous) == previous.size());
			output.close();

			// The invalid ZIP fails extraction if a retry is attempted. Both files must survive.
			const bool retry = overwrite && removeZip;
			const auto expected = retry ? Image::SaveResult::Error : Image::SaveResult::AlreadyExistsDisk;
			assertDownload(profile, img, &downloader, {{ zip, Image::Size::Full, expected }}, true, false, false, false);
			REQUIRE(detailsSpy.count() == (retry ? 1 : 0));
			REQUIRE(output.open(QFile::ReadOnly));
			REQUIRE(output.readAll() == previous);
		}

		SECTION("A retained ZIP does not hide the registered animation from metadata updates")
		{
			if (Exiftool::version().isEmpty()) {
				SKIP("Exiftool is not installed");
			}
			settings->setValue("Save/ConvertUgoiraDeleteOriginal", false);
			settings->setValue("Save/MetadataDatabase", true);
			settings->setValue("Save/MetadataUpdateExisting", true);
			settings->setValue("Save/MetadataExiftoolExtensions", "apng");
			settings->setValue("Save/MetadataExiftoolSidecar", "only");
			settings->beginWriteArray("Save/MetadataExiftool");
			settings->setArrayIndex(0);
			settings->setValue("key", "XMP:Creator");
			settings->setValue("value", "%id%");
			settings->endArray();

			REQUIRE(QFile::copy("tests/resources/image_200x200.png", target));
			const bool registered = GENERATE(false, true);
			if (registered) {
				profile->addMd5(img->md5(), target);
			}
			const QString sidecar = target + ".xmp";
			const QList<ImageSaveResult> expected {{ zip, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }};
			assertDownload(profile, img, &downloader, expected, true, false, false, false);
			REQUIRE(QFile::exists(sidecar) == registered);
			REQUIRE(profile->metadataDatabase()->exists(site->url(), "7331", img->md5()) == registered);
			if (registered) {
				REQUIRE(QFile::remove(sidecar));
				settings->setValue("Save/MetadataUpdateExisting", false);
				assertDownload(profile, img, &downloader, expected, true, false, false, false);
				REQUIRE(QFileInfo(sidecar).size() > 0);
			}
		}

		SECTION("Skip when conversion is disabled")
		{
			settings->setValue("Save/ConvertUgoira", false);
			assertDownload(profile, img, &downloader, {{ zip, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true, false, false, false);
			REQUIRE(detailsSpy.isEmpty());
		}

		SECTION("Never convert a different file under a registered filename")
		{
			REQUIRE(QFile::remove(zip));
			REQUIRE(QFile::copy("tests/resources/image_200x200.png", zip));
			assertDownload(profile, img, &downloader, {{ zip, Image::Size::Full, Image::SaveResult::Error }}, true, false, false, false);
			REQUIRE_FALSE(QFile::exists(target));
		}

		SECTION("Keep the ZIP on metadata or conversion failure")
		{
			CustomNetworkAccessManager::NextFiles.enqueue("404");
			assertDownload(profile, img, &downloader, {{ "", Image::Size::Full, Image::SaveResult::DetailsLoadError }}, false);
			REQUIRE(QFile::exists(zip));
			assertDownload(profile, img, &downloader, {{ zip, Image::Size::Full, Image::SaveResult::Error }}, true, false, false, false);
			REQUIRE(img->ugoiraFrameInformation().size() == 2);
			REQUIRE_FALSE(QFile::exists(target));
			REQUIRE(profile->md5Exists(img->md5()).contains(zip));
		}
	}

	SECTION("SuccessLoadTags")
	{
		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "%copyright%.%ext%", "tests/resources/tmp", 1, false, false, nullptr, true, false);

		QList<ImageSaveResult> expected;
		expected.append({ QDir::toNativeSeparators("tests/resources/tmp/to heart 2.jpg"), Image::Size::Full, Image::SaveResult::Saved });

		assertDownload(profile, img, &downloader, expected, true);
	}

	SECTION("SuccessLoadTagsExternal")
	{
		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "out.jpg", "tests/resources/tmp", 1, false, false, nullptr, true, false);

		// Delete already existing
		QFile logFile("tests/resources/tmp/savelog.txt");
		if (logFile.exists()) {
			logFile.remove();
		}

		QSettings *settings = profile->getSettings();
		settings->setValue("LogFiles/0/locationType", 1);
		settings->setValue("LogFiles/0/uniquePath", logFile.fileName());
		settings->setValue("LogFiles/0/content", "%copyright%");

		QList<ImageSaveResult> expected;
		expected.append({ QDir::toNativeSeparators("tests/resources/tmp/out.jpg"), Image::Size::Full, Image::SaveResult::Saved });

		assertDownload(profile, img, &downloader, expected, true);

		REQUIRE(logFile.exists());
		REQUIRE(logFile.open(QFile::ReadOnly | QFile::Text));
		REQUIRE(QString(logFile.readAll()) == QString("to heart 2"));

		logFile.close();
		logFile.remove();

		settings->remove("LogFiles/0/locationType");
		settings->remove("LogFiles/0/uniquePath");
		settings->remove("LogFiles/0/content");
	}

	SECTION("SuccessLoadSize")
	{
		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "%copyright%.%ext%", "tests/resources/tmp", 1, false, false, nullptr, true, false);

		QList<ImageSaveResult> expected;
		expected.append({ QDir::toNativeSeparators("tests/resources/tmp/to heart 2.jpg"), Image::Size::Full, Image::SaveResult::Saved });

		REQUIRE(img->size().isEmpty());
		assertDownload(profile, img, &downloader, expected, true);
		REQUIRE(img->size() == QSize(1, 1));
	}

	SECTION("OpenError")
	{
		const QString blocked = dir.filePath("blocked");
		REQUIRE(QFile::copy("tests/resources/image_1x1.png", blocked));
		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "out.jpg", blocked, 1, false, false, nullptr, false, false);
		const QString dest = QDir::toNativeSeparators(blocked + "/out.jpg");
		assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::Error }}, false);
	}

	SECTION("NotFound")
	{
		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "out.jpg", "tests/resources/tmp", 1, false, false, nullptr, false, false);

		QList<ImageSaveResult> expected;
		expected.append({ QDir::toNativeSeparators("tests/resources/tmp/out.jpg"), Image::Size::Full, Image::SaveResult::NotFound });

		CustomNetworkAccessManager::NextFiles.append("404");

		assertDownload(profile, img, &downloader, expected, false);
	}

	SECTION("NetworkError")
	{
		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "out.jpg", "tests/resources/tmp", 1, false, false, nullptr, false, false);

		QList<ImageSaveResult> expected;
		expected.append({ QDir::toNativeSeparators("tests/resources/tmp/out.jpg"), Image::Size::Full, Image::SaveResult::NetworkError });

		CustomNetworkAccessManager::NextFiles.append("500");

		assertDownload(profile, img, &downloader, expected, false);
	}

	SECTION("Save As resolves the destination before recording a downloaded MD5")
	{
		enum class Choice
		{
			Cancel,
			Blocked,
			Save,
		};
		const auto choice = GENERATE(Choice::Cancel, Choice::Blocked, Choice::Save);
		const bool save = choice == Choice::Save;
		QTemporaryDir dir;
		REQUIRE(dir.isValid());
		profile->getSettings()->setValue("Save/MetadataDatabase", true);
		profile->getSettings()->setValue("tempPathOverride", dir.path());
		auto img = createImage(profile, site, true);
		// A file in place of the parent directory makes publication fail.
		if (choice == Choice::Blocked) {
			REQUIRE(QFile::copy("tests/resources/image_1x1.png", dir.filePath("blocked")));
		}
		const QString dest = QDir::toNativeSeparators(dir.filePath(choice == Choice::Blocked ? "blocked/chosen.jpg" : "chosen.jpg"));
		QString temporary, md5;
		int records = -1;
		ImageDownloader downloader(profile, img, [&]() {
			temporary = img->savePath();
			md5 = img->md5();
			records = profile->metadataDatabase()->count();
			return choice == Choice::Cancel ? QString() : dest;
		}, nullptr);

		QList<ImageSaveResult> expected;
		if (choice != Choice::Cancel) {
			expected.append({ dest, Image::Size::Full, save ? Image::SaveResult::Saved : Image::SaveResult::Error });
		}
		assertDownload(profile, img, &downloader, expected, save, false, false, false);
		REQUIRE_FALSE(md5.isEmpty());
		REQUIRE(records == 0);
		REQUIRE_FALSE(QFile::exists(temporary));
		REQUIRE(img->savePath() == (save ? dest : QString()));
		REQUIRE(profile->metadataDatabase()->count() == (save ? 1 : 0));
		REQUIRE(profile->md5Exists(md5) == (save ? QStringList(dest) : QStringList()));
	}

	SECTION("OriginalMd5")
	{
		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "%md5%.%ext%", "tests/resources/tmp", 1, false, false, nullptr, false, false);

		QList<ImageSaveResult> expected;
		expected.append({ QDir::toNativeSeparators("tests/resources/tmp/1bc29b36f623ba82aaf6724fd3b16718.jpg"), Image::Size::Full, Image::SaveResult::Saved });

		assertDownload(profile, img, &downloader, expected, true);
	}

	SECTION("GeneratedMd5")
	{
		auto img = createImage(profile, site, true);
		ImageDownloader downloader(profile, img, "%md5%.%ext%", "tests/resources/tmp", 1, false, false, nullptr, false, false);

		QList<ImageSaveResult> expected;
		expected.append({ QDir::toNativeSeparators("tests/resources/tmp/956ddde86fb5ce85218b21e2f49e5c50.jpg"), Image::Size::Full, Image::SaveResult::Saved });

		assertDownload(profile, img, &downloader, expected, true);
	}

	SECTION("A second save can resolve %md5% without a media URL")
	{
		const bool registered = GENERATE(true, false);
		profile->getSettings()->setValue("Save/MetadataDatabase", true);
		const QString folder = "tests/resources/tmp";
		const QString md5 = "956ddde86fb5ce85218b21e2f49e5c50";
		const QString dest = QDir::toNativeSeparators(folder + "/" + md5 + ".jpg");
		auto original = createImage(profile, site, true);
		original->setGalleryCount(1);
		ImageDownloader first(profile, original, "%md5%.jpg", folder, 1, registered, false);
		assertDownload(profile, original, &first, {{ dest, Image::Size::Full, Image::SaveResult::Saved }}, true, false, false, false);
		REQUIRE(profile->metadataDatabase()->count() == 1);
		REQUIRE(profile->md5Exists(md5).isEmpty() == !registered);

		auto img = createImage(profile, site, true);
		img->setGalleryCount(1);
		img->setUrl({});
		REQUIRE(img->token<QString>("md5").isEmpty());
		ImageDownloader second(profile, img, "%md5%.jpg", folder, 1, true, false);
		assertDownload(profile, img, &second, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true);
		REQUIRE(img->token<QString>("md5") == md5);
	}

	SECTION("Save As can suggest the registered original's MD5 without caching it as a source hash")
	{
		QSettings *settings = profile->getSettings();
		settings->setValue("Save/MetadataDatabase", true);
		auto img = createImage(profile, site, true);
		const auto stored = createImage(profile, site)->metadataDatabaseEntry();
		REQUIRE(profile->metadataDatabase()->save(stored));
		profile->addMd5(stored.md5, "tests/resources/image_1x1.png");
		const Filename format("%md5%.jpg");
		img->restoreMetadataMd5(img->preferredDownloadSize());
		REQUIRE_FALSE(format.needTemporaryFile(img->tokens(profile)));
		REQUIRE(format.path(*img, profile).first() == stored.md5 + ".jpg");
		QJsonObject json;
		img->write(json);
		REQUIRE(json["md5"].toString().isEmpty());

		settings->setValue("Save/downloadoriginals", false);
		img->restoreMetadataMd5(img->preferredDownloadSize());
		REQUIRE(format.needTemporaryFile(img->tokens(profile)));
	}

	SECTION("Stored hashes require the post's complete identity")
	{
		profile->getSettings()->setValue("Save/MetadataDatabase", true);
		const auto stored = createImage(profile, site)->metadataDatabaseEntry();
		REQUIRE(profile->metadataDatabase()->save(stored));
		const QString local = QDir::toNativeSeparators(dir.filePath("local.png"));
		REQUIRE(QFile::copy("tests/resources/image_1x1.png", local));
		profile->addMd5(stored.md5, local);

		const QVariantMap composite { { "service", "other" }, { "user", "42" }, { "id", stored.id } };
		auto other = ImageFactory::build(site, { { "id", stored.id } }, composite, {}, profile);
		other->restoreMetadataMd5(Image::Size::Full);
		REQUIRE(other->md5().isEmpty());

		auto img = createImage(profile, site, true);
		REQUIRE_FALSE(img->matchesFile(local)); // A matching filename alone is insufficient.
		img->setSavePath(local);
		REQUIRE(img->md5() != stored.md5); // Simulate a viewer opening a file changed by embedded metadata.
		img->restoreMetadataMd5(Image::Size::Full);
		REQUIRE(img->md5() == stored.md5);
		REQUIRE(img->matchesFile(local));

		auto fresh = createImage(profile, site, true);
		fresh->setSavePath("tests/resources/image_1x1.png");
		fresh->restoreMetadataMd5(Image::Size::Full);
		REQUIRE(fresh->md5() == getFileMd5("tests/resources/image_1x1.png"));
	}

	SECTION("An existing file without a source MD5 can refresh its metadata")
	{
		QSettings *settings = profile->getSettings();
		settings->setValue("Save/MetadataDatabase", true);
		settings->setValue("Save/MetadataUpdateExisting", true);
		settings->setValue("Save/MetadataRefresh", true);
		auto img = createImage(profile, site, true, QDateTime::currentDateTime());
		auto stored = img->metadataDatabaseEntry();
		stored.md5 = "1bc29b36f623ba82aaf6724fd3b16718";
		stored.allTags = QStringList { "previous" };
		REQUIRE(profile->metadataDatabase()->save(stored));
		const QString dest = QDir::toNativeSeparators(dir.filePath("existing.jpg"));
		REQUIRE(QFile::copy("tests/resources/image_1x1.png", dest));
		profile->addMd5(stored.md5, dest);

		ImageDownloader downloader(profile, img, QStringList { dest }, 1, true, false);
		assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true);
		REQUIRE(profile->metadataDatabase()->get(stored.md5).first().allTags == img->tagsString());
		REQUIRE(profile->metadataDatabase()->count() == 1);
	}

	SECTION("Pages sharing a post ID reuse only their own registered file")
	{
		const QString action = GENERATE(QString("ignore"), QString("copy"));
		QSettings *settings = profile->getSettings();
		settings->setValue("Save/MetadataDatabase", true);
		settings->setValue("Save/md5Duplicates", action);
		const auto gallery = ImageFactory::build(site, { { "type", "gallery" }, { "id", "7331" }, { "gallery_count", "2" } }, profile);
		auto img = ImageFactory::build(site, { { "id", "7331" }, { "position", "2" } }, profile);
		img->setParentGallery(gallery);
		auto page = img->metadataDatabaseEntry();
		page.gallery.position = 1;
		page.md5 = "00000000000000000000000000000000";
		REQUIRE(profile->metadataDatabase()->save(page));
		page.gallery.position = 2;
		page.md5 = "1bc29b36f623ba82aaf6724fd3b16718";
		REQUIRE(profile->metadataDatabase()->save(page));
		// Embedded metadata can change the bytes of a registered file.
		profile->addMd5(page.md5, "tests/resources/image_1x1.png");

		const QString dest = QDir::toNativeSeparators("tests/resources/tmp/" + page.md5 + ".jpg");
		ImageDownloader downloader(profile, img, "%md5%.jpg", "tests/resources/tmp", 1, true, false);
		const auto result = action == "copy" ? Image::SaveResult::Copied : Image::SaveResult::AlreadyExistsMd5;
		assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, result }}, action == "copy");
		REQUIRE(img->md5() == page.md5);
	}

	SECTION("Missing or ambiguous local evidence falls back to the downloaded MD5")
	{
		const QString mode = GENERATE(QString("deleted"), QString("ambiguous"), QString("collision"), QString("disabled"), QString("save"));
		CAPTURE(mode);
		QSettings *settings = profile->getSettings();
		settings->setValue("Save/MetadataDatabase", mode != "disabled");
		settings->setValue("Save/keepDeletedMd5", true);
		settings->setValue("Save/md5Duplicates", mode == "save" ? "save" : "ignore");
		auto img = createImage(profile, site, true);
		auto stored = img->metadataDatabaseEntry();
		stored.md5 = "1bc29b36f623ba82aaf6724fd3b16718";
		REQUIRE(profile->metadataDatabase()->save(stored));
		if (mode == "collision") {
			REQUIRE(QFile::copy("tests/resources/image_1x1.png", dir.filePath(stored.md5 + ".jpg")));
		} else {
			profile->addMd5(stored.md5, mode == "deleted" ? "tests/resources/deleted.jpg" : "tests/resources/image_1x1.png");
		}
		if (mode == "ambiguous") {
			stored.md5 = "00000000000000000000000000000000";
			REQUIRE(profile->metadataDatabase()->save(stored));
		}

		const QString md5 = "956ddde86fb5ce85218b21e2f49e5c50";
		const QString dest = QDir::toNativeSeparators(dir.filePath(md5 + ".jpg"));
		ImageDownloader downloader(profile, img, "%md5%.jpg", "tests/resources/tmp", 1, true, false);
		assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::Saved }}, true);
		REQUIRE(img->md5() == md5);
	}

	SECTION("RotateExtension")
	{
		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "%md5%.%ext%", "tests/resources/tmp", 1, false, false, nullptr, false, true);

		QList<ImageSaveResult> expected;
		expected.append({ QDir::toNativeSeparators("tests/resources/tmp/1bc29b36f623ba82aaf6724fd3b16718.png"), Image::Size::Full, Image::SaveResult::Saved });

		CustomNetworkAccessManager::NextFiles.append("404");

		assertDownload(profile, img, &downloader, expected, true);
	}

	SECTION("SampleFallback")
	{
		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "%md5%.%ext%", "tests/resources/tmp", 1, false, false, nullptr, false, false);

		QList<ImageSaveResult> expected;
		expected.append({ QDir::toNativeSeparators("tests/resources/tmp/1bc29b36f623ba82aaf6724fd3b16718.jpg"), Image::Size::Sample, Image::SaveResult::Saved });

		CustomNetworkAccessManager::NextFiles.append("404");

		assertDownload(profile, img, &downloader, expected, true, false, true);
	}

	SECTION("Blacklisted")
	{
		Blacklist blacklist(QStringList() << "tag1");

		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "out.jpg", "tests/resources/tmp", 1, false, false, nullptr, false, false);
		downloader.setBlacklist(&blacklist);

		QList<ImageSaveResult> expected;
		expected.append({ QDir::toNativeSeparators("tests/resources/tmp/out.jpg"), Image::Size::Full, Image::SaveResult::Blacklisted });

		assertDownload(profile, img, &downloader, expected, false);

		profile->removeBlacklistedTag("tag1");
	}

	SECTION("Resize too big image")
	{
		QSettings *settings = profile->getSettings();
		settings->setValue("ImageSize/maxWidthEnabled", true);
		settings->setValue("ImageSize/maxWidth", 50);

		CustomNetworkAccessManager::NextFiles.enqueue("../gui/resources/images/colors/original.jpg"); // 256x256
		QString path = QDir::toNativeSeparators("tests/resources/tmp/out.jpg");

		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "out.jpg", "tests/resources/tmp", 1, false, false, nullptr, false, false);

		QList<ImageSaveResult> expected;
		expected.append({ path, Image::Size::Full, Image::SaveResult::Saved });

		assertDownload(profile, img, &downloader, expected, true, false, false, false);
		REQUIRE(QImage(path).size() == QSize(50, 50));
		QFile::remove(path);

		settings->remove("ImageSize/maxWidthEnabled");
		settings->remove("ImageSize/maxWidth");
	}

	SECTION("Resize already small image")
	{
		QSettings *settings = profile->getSettings();
		settings->setValue("ImageSize/maxWidthEnabled", true);
		settings->setValue("ImageSize/maxWidth", 500);

		CustomNetworkAccessManager::NextFiles.enqueue("../gui/resources/images/colors/original.jpg"); // 256x256
		QString path = QDir::toNativeSeparators("tests/resources/tmp/out.jpg");

		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "out.jpg", "tests/resources/tmp", 1, false, false, nullptr, false, false);

		QList<ImageSaveResult> expected;
		expected.append({ path, Image::Size::Full, Image::SaveResult::Saved });

		assertDownload(profile, img, &downloader, expected, true, false, false, false);
		REQUIRE(QImage(path).size() == QSize(256, 256));
		QFile::remove(path);

		settings->remove("ImageSize/maxWidthEnabled");
		settings->remove("ImageSize/maxWidth");
	}

	SECTION("Skip details for existing images")
	{
		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "something.%ext%", "tests/resources/tmp", 1, false, false, nullptr, true, false);

		QList<ImageSaveResult> expected;
		expected.append({ QDir::toNativeSeparators("tests/resources/tmp/something.jpg"), Image::Size::Full, Image::SaveResult::AlreadyExistsMd5 });

		profile->getSettings()->setValue("Save/md5Duplicates", "ignore");
		profile->getSettings()->setValue("Save/md5DuplicatesSameDir", "save");
		profile->getSettings()->setValue("Exec/SQL/image", "SELECT %copyright%");
		profile->addMd5(img->md5(), "tests/resources/image_1x1.png");

		assertDownload(profile, img, &downloader, expected, false);
		REQUIRE(img->token("copyright", QString()) == QString());
	}

	SECTION("Skip details for existing images (same dir)")
	{
		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "something.%ext%", "tests/resources", 1, false, false, nullptr, true, false);

		QList<ImageSaveResult> expected;
		expected.append({ QDir::toNativeSeparators("tests/resources/something.jpg"), Image::Size::Full, Image::SaveResult::AlreadyExistsMd5 });

		profile->getSettings()->setValue("Save/md5Duplicates", "save");
		profile->getSettings()->setValue("Save/md5DuplicatesSameDir", "ignore");
		profile->getSettings()->setValue("Exec/SQL/image", "SELECT %copyright%");
		profile->addMd5(img->md5(), "tests/resources/image_1x1.png");

		assertDownload(profile, img, &downloader, expected, false);
		REQUIRE(img->token("copyright", QString()) == QString());
	}

	SECTION("Only hash existing destinations missing their source MD5 registration")
	{
		const bool registered = GENERATE(true, false);
		auto img = createImage(profile, site);
		const QString path = QDir::toNativeSeparators("tests/resources/tmp/out.jpg");
		REQUIRE(QFile("tests/resources/image_1x1.png").copy(path));
		if (registered) {
			profile->addMd5(img->md5(), path);
		}

		ImageDownloader downloader(profile, img, "out.jpg", "tests/resources/tmp", 1, true, false, nullptr, false, false);
		const QList<ImageSaveResult> expected {{ path, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }};
		assertDownload(profile, img, &downloader, expected, true, false, false, false);

		const QStringList actualHashPaths = profile->md5Exists("956ddde86fb5ce85218b21e2f49e5c50");
		REQUIRE(actualHashPaths == (registered ? QStringList() : QStringList { path }));
		REQUIRE(QFile::remove(path));
	}

	SECTION("Do not rehash registered destinations when saving multiple paths")
	{
		auto img = createImage(profile, site);
		const QString existing = QDir::toNativeSeparators("tests/resources/tmp/existing.jpg");
		const QString added = QDir::toNativeSeparators("tests/resources/tmp/added.jpg");
		REQUIRE(QFile("tests/resources/image_1x1.png").copy(existing));
		profile->addMd5(img->md5(), existing);
		profile->getSettings()->setValue("Save/md5Duplicates", "copy");
		profile->getSettings()->setValue("Save/md5DuplicatesSameDir", "copy");

		ImageDownloader downloader(profile, img, QStringList { existing, added }, 1, true, false, nullptr, false);
		const QList<ImageSaveResult> expected {
			{ existing, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk },
			{ added, Image::Size::Full, Image::SaveResult::Copied },
		};
		assertDownload(profile, img, &downloader, expected, true, false, false, false);

		REQUIRE(profile->md5Exists("956ddde86fb5ce85218b21e2f49e5c50").isEmpty());
		REQUIRE(profile->md5Exists(img->md5()).contains(added));
		REQUIRE(QFile::remove(existing));
		REQUIRE(QFile::remove(added));
	}

	SECTION("Process new files in the temporary directory when one is set")
	{
		QDir workRoot("tests/resources/tmp-work");
		REQUIRE(workRoot.removeRecursively());
		REQUIRE(workRoot.mkpath("."));
		profile->getSettings()->setValue("tempPathOverride", workRoot.absolutePath());

		// Writing next to the destination ("<destination>.tmp") would fail, since a directory is in the way
		QDir destDir("tests/resources/tmp");
		REQUIRE(QDir(destDir.filePath("added.jpg.tmp")).removeRecursively());
		REQUIRE(destDir.mkdir("added.jpg.tmp"));

		auto img = createImage(profile, site);
		const QString added = QDir::toNativeSeparators("tests/resources/tmp/added.jpg");
		const QString existing = QDir::toNativeSeparators("tests/resources/tmp/existing.jpg");
		REQUIRE(QFile("tests/resources/image_1x1.png").copy(existing));

		ImageDownloader downloader(profile, img, QStringList { added, existing }, 1, false, false, nullptr, false);
		const QList<ImageSaveResult> expected {
			{ added, Image::Size::Full, Image::SaveResult::Saved },
			{ existing, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk },
		};
		assertDownload(profile, img, &downloader, expected, true);
		profile->getSettings()->remove("tempPathOverride");
		REQUIRE(destDir.rmdir("added.jpg.tmp"));

		// Nothing is left behind, neither in the temporary directory nor at the destination
		REQUIRE(workRoot.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
		REQUIRE(destDir.entryList(QDir::Files).isEmpty());
		REQUIRE(workRoot.removeRecursively());
	}

	SECTION("Skip details")
	{
		auto img = createImage(profile, site);
		QSignalSpy detailsSpy(img.data(), &Image::finishedLoadingTags);
		QSettings *settings = profile->getSettings();
		settings->setValue("Save/md5Duplicates", "copy");
		settings->setValue("Save/md5DuplicatesSameDir", "copy");

		SECTION("Copy to a new destination")
		{
			const bool sameDir = GENERATE(false, true);
			const QString tagRequirement = GENERATE(QString(), QString("Exec/SQL/image"), QString("LogFiles/0/content"));
			CAPTURE(sameDir, tagRequirement);
			const QString source = QDir::toNativeSeparators(sameDir ? "tests/resources/tmp/source.png" : "tests/resources/image_1x1.png");
			if (sameDir) {
				REQUIRE(QFile("tests/resources/image_1x1.png").copy(source));
			}
			settings->setValue(sameDir ? "Save/md5Duplicates" : "Save/md5DuplicatesSameDir", "save");
			if (!tagRequirement.isEmpty()) {
				settings->setValue(tagRequirement, "%copyright%");
			}
			if (tagRequirement == "LogFiles/0/content") {
				settings->setValue("LogFiles/0/locationType", 1);
				settings->setValue("LogFiles/0/uniquePath", "tests/resources/tmp/savelog.txt");
			}
			profile->addMd5(img->md5(), source);

			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/something.jpg");
			ImageDownloader downloader(profile, img, "something.%ext%", "tests/resources/tmp", 1, false, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::Copied }}, true);
			REQUIRE(detailsSpy.count() == (tagRequirement.isEmpty() ? 0 : 1));
			REQUIRE(img->token("copyright", QString()) == (tagRequirement.isEmpty() ? QString() : QString("to_heart_2")));
			REQUIRE(QFile::exists(source));
			if (sameDir) {
				REQUIRE(QFile::remove(source));
			}
		}

		SECTION("Destination already exists")
		{
			const QString filename = GENERATE(QString("something.%ext%"), QString("%id%_%md5%.%ext%"));
			const bool registered = GENERATE(false, true);
			const bool metadata = GENERATE(false, true);
			CAPTURE(filename, registered, metadata);
			const QString dest = img->paths(filename, "tests/resources/tmp", 1).first();
			REQUIRE(QFile("tests/resources/image_1x1.png").copy(dest));
			settings->setValue("Exec/SQL/image", "SELECT %copyright%");
			if (registered) {
				profile->addMd5(img->md5(), dest);
			}
			if (metadata) {
				settings->beginWriteArray("Save/MetadataExiftool");
				settings->setArrayIndex(0);
				settings->setValue("key", "XMP:Creator");
				settings->setValue("value", "%copyright%");
				settings->endArray();
			}

			ImageDownloader downloader(profile, img, filename, "tests/resources/tmp", 1, false, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true);
			REQUIRE(detailsSpy.isEmpty());
			REQUIRE(img->token("copyright", QString()) == QString());
		}

		SECTION("Filename needs details")
		{
			const bool sourceInTarget = GENERATE(false, true);
			const bool subdirectory = GENERATE(false, true);
			CAPTURE(sourceInTarget, subdirectory);
			const QString sourceDir = "tests/resources/tmp/artist";
			const QString source = QDir::toNativeSeparators(sourceInTarget ? sourceDir + "/already.png" : "tests/resources/image_1x1.png");
			if (sourceInTarget) {
				REQUIRE(QDir().mkpath(sourceDir));
				REQUIRE(QFile("tests/resources/image_1x1.png").copy(source));
			}
			profile->addMd5(img->md5(), source);

			const QString filename = subdirectory ? "%copyright%/%md5%.%ext%" : "%copyright%.%ext%";
			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/" + (subdirectory ? "to heart 2/" + img->md5() : "to heart 2") + ".jpg");
			ImageDownloader downloader(profile, img, filename, "tests/resources/tmp", 1, false, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::Copied }}, true);
			REQUIRE(detailsSpy.count() == 1);
			REQUIRE(img->token("copyright", QString()) == QString("to_heart_2"));
			REQUIRE(QFile::exists(source));
			if (sourceInTarget) {
				REQUIRE(QFile::remove(source));
				REQUIRE(QDir().rmdir(sourceDir));
			}
			if (subdirectory) {
				REQUIRE(QDir().rmdir("tests/resources/tmp/to heart 2"));
			}
		}

		SECTION("New copy needs details for metadata")
		{
			const QString oldName = QDir::toNativeSeparators("tests/resources/tmp/1_1bc29b36f623ba82aaf6724fd3b16718.jpg");
			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/7331_1bc29b36f623ba82aaf6724fd3b16718.jpg");
			REQUIRE(QFile("tests/resources/image_1x1.png").copy(oldName));
			profile->addMd5(img->md5(), oldName);
			settings->beginWriteArray("Save/MetadataExiftool");
			settings->setArrayIndex(0);
			settings->setValue("key", "XMP:Creator");
			settings->setValue("value", "%copyright%");
			settings->endArray();

			ImageDownloader downloader(profile, img, "%id%_%md5%.%ext%", "tests/resources/tmp", 1, false, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::Copied }}, true);
			REQUIRE(detailsSpy.count() == 1);
			REQUIRE(img->token("copyright", QString()) == QString("to_heart_2"));
			REQUIRE(QFile::remove(oldName));
			QFile::remove(dest + ".xmp");
		}
	}

	SECTION("Update metadata of existing files")
	{
		QSettings *settings = profile->getSettings();
		settings->setValue("Save/MetadataUpdateExisting", true);
		settings->setValue("Save/MetadataDatabase", true);
		settings->beginWriteArray("Save/MetadataExiftool");
		settings->setArrayIndex(0);
		settings->setValue("key", "XMP:Creator");
		settings->setValue("value", "%copyright%");
		settings->endArray();

		// Only files known to contain the image are updated: the fake file has another MD5, so it must be registered
		const auto createExisting = [&](const QString &path) {
			REQUIRE(QFile("tests/resources/image_1x1.png").copy(path));
			profile->addMd5("1bc29b36f623ba82aaf6724fd3b16718", path);
		};

		SECTION("Missing or empty sidecars are repaired in sidecar-only mode")
		{
			// Even without the metadata database nor updating existing files
			settings->setValue("Save/MetadataDatabase", false);
			settings->setValue("Save/MetadataUpdateExisting", false);

			const QString mode = GENERATE(QString("only"), QString("on_error"), QString("both"));
			const auto state = GENERATE(QString("missing"), QString("empty"), QString("populated"));
			CAPTURE(mode, state);
			settings->setValue("Save/MetadataExiftoolSidecar", mode);

			auto img = createImage(profile, site);
			QSignalSpy detailsSpy(img.data(), &Image::finishedLoadingTags);
			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/existing.jpg");
			const QString sidecar = dest + ".xmp";
			createExisting(dest);
			if (state != "missing") {
				REQUIRE(writeFile(sidecar, state == "empty" ? "" : "existing"));
			}

			ImageDownloader downloader(profile, img, "existing.jpg", "tests/resources/tmp", 1, false, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true);

			// The metadata needs the copyright, so details are only loaded when repairing the sidecar
			const bool shouldRepair = mode == "only" && state != "populated";
			REQUIRE(detailsSpy.count() == (shouldRepair ? 1 : 0));
			if (shouldRepair && !Exiftool::version().isEmpty()) {
				REQUIRE(QFileInfo(sidecar).size() > 0);
			} else if (!shouldRepair) {
				REQUIRE(QFile::exists(sidecar) == (state != "missing"));
				REQUIRE(QFileInfo(sidecar).size() == (state == "populated" ? 8 : 0));
			}

			QFile::remove(sidecar);
		}

		SECTION("New media does not overwrite a sibling's extensionless sidecar")
		{
			if (Exiftool::version().isEmpty()) {
				SKIP("Exiftool is not installed");
			}
			const bool staged = GENERATE(false, true);
			const bool siblingEnabled = GENERATE(true, false);
			CAPTURE(staged, siblingEnabled);
			if (!siblingEnabled) {
				settings->setValue("Save/MetadataExiftoolExtensions", "jpg");
			}
			QTemporaryDir folder;
			REQUIRE(folder.isValid());
			if (staged) {
				settings->setValue("tempPathOverride", folder.path());
			}
			settings->setValue("Save/MetadataExiftoolSidecar", "only");
			settings->setValue("Save/MetadataExiftoolSidecarNoExtension", true);
			settings->setValue("Save/MetadataExiftool/1/value", "%id%");
			settings->setValue("Save/md5DuplicatesSameDir", "copy");
			const QString source = QDir::toNativeSeparators(folder.filePath("source.jpg"));
			const QString dest = QDir::toNativeSeparators(folder.filePath("photo.jpg"));
			const QString sidecar = folder.filePath("photo.xmp");
			createExisting(source);
			REQUIRE(QFile::copy(source, folder.filePath("photo.png")));
			REQUIRE(profile->getExiftool().start());
			REQUIRE(profile->getExiftool().setMetadata(sidecar, {{ "XMP:Creator", "sibling" }}, false, true, Exiftool::SidecarFile::No));
			QFile xmp(sidecar);
			REQUIRE(xmp.open(QFile::ReadOnly));
			const QByteArray before = xmp.readAll();
			xmp.close();
			REQUIRE_FALSE(before.isEmpty());

			auto img = createImage(profile, site);
			ImageDownloader downloader(profile, img, QStringList { dest }, 1, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::Copied }}, true);
			REQUIRE(xmp.open(QFile::ReadOnly));
			REQUIRE(xmp.readAll() == before);
			REQUIRE(profile->metadataDatabase()->get(img->md5()).isEmpty());
		}

		SECTION("An ignored duplicate with a sidecar does not skip details for a missing destination sidecar")
		{
			settings->setValue("Save/MetadataUpdateExisting", false);
			settings->setValue("Save/MetadataExiftoolSidecar", "only");
			settings->setValue("Save/md5DuplicatesSameDir", "ignore");
			QTemporaryDir dir;
			REQUIRE(dir.isValid());
			const QString dest = QDir::toNativeSeparators(dir.filePath("existing.png"));
			const QString duplicate = QDir::toNativeSeparators(dir.filePath("duplicate.png"));
			REQUIRE(QFile::copy("tests/resources/image_1x1.png", dest));
			REQUIRE(QFile::copy(dest, duplicate));
			REQUIRE(writeFile(duplicate + ".xmp", "existing"));

			auto img = createImage(profile, site, true);
			img->setSavePath(dest);
			profile->addMd5(img->md5(), duplicate);
			QSignalSpy detailsSpy(img.data(), &Image::finishedLoadingTags);
			ImageDownloader downloader(profile, img, QStringList { dest }, 1, false, false, nullptr, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true);
			REQUIRE(detailsSpy.count() == 1);
			REQUIRE(img->token("copyright", QString()) == QString("to_heart_2"));
		}

		SECTION("Requires the metadata database")
		{
			settings->setValue("Save/MetadataDatabase", false);

			auto img = createImage(profile, site);
			QSignalSpy detailsSpy(img.data(), &Image::finishedLoadingTags);
			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/existing.jpg");
			createExisting(dest);

			ImageDownloader downloader(profile, img, "existing.jpg", "tests/resources/tmp", 1, false, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true);
			REQUIRE(detailsSpy.isEmpty());
			REQUIRE(!QFile::exists(dest + ".xmp"));
		}

		SECTION("Destination already exists")
		{
			auto img = createImage(profile, site);
			QSignalSpy detailsSpy(img.data(), &Image::finishedLoadingTags);
			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/existing.jpg");
			createExisting(dest);

			ImageDownloader downloader(profile, img, "existing.jpg", "tests/resources/tmp", 1, false, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true);
			REQUIRE(detailsSpy.count() == 1);
			REQUIRE(img->token("copyright", QString()) == QString("to_heart_2"));

			const QList<MetadataDatabaseEntry> entries = profile->metadataDatabase()->get(img->md5());
			REQUIRE(entries.count() == 1);
			REQUIRE(entries[0].website == QString("danbooru.donmai.us"));
			REQUIRE(entries[0].id == QString("7331"));
			REQUIRE(entries[0].tags.value("copyright") == QStringList("to_heart_2"));
			QFile::remove(dest + ".xmp");
		}

		SECTION("Another image with the same file name is never modified")
		{
			const QString mode = GENERATE(QString("only"), QString("on_error"));
			CAPTURE(mode);
			settings->setValue("Save/MetadataExiftoolSidecar", mode);
			settings->setValue("Save/MetadataUpdateExisting", mode != "only"); // Only repair the missing sidecar file

			auto img = createImage(profile, site);
			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/existing.jpg");
			REQUIRE(QFile("tests/resources/image_1x1.png").copy(dest)); // Not registered, and not the same MD5
			const QDateTime fileDate = QDateTime::currentDateTime().addDays(-30);
			REQUIRE(setFileCreationDate(dest, fileDate));

			ImageDownloader downloader(profile, img, "existing.jpg", "tests/resources/tmp", 1, true, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true, false, false, false);
			REQUIRE(QFileInfo(dest).lastModified().toSecsSinceEpoch() == fileDate.toSecsSinceEpoch());
			REQUIRE(!QFile::exists(dest + ".xmp"));
			REQUIRE(profile->metadataDatabase()->get(img->md5()).isEmpty());
			REQUIRE(QFile::remove(dest));
		}

		SECTION("File already exists elsewhere and MD5 duplicates are ignored")
		{
			auto img = createImage(profile, site);
			QSignalSpy detailsSpy(img.data(), &Image::finishedLoadingTags);
			const QString duplicate = QDir::toNativeSeparators("tests/resources/tmp/duplicate.png");
			REQUIRE(QFile("tests/resources/image_1x1.png").copy(duplicate));
			profile->addMd5(img->md5(), duplicate);
			settings->setValue("Save/md5Duplicates", "ignore");
			settings->setValue("Save/md5DuplicatesSameDir", "ignore");

			ImageDownloader downloader(profile, img, "something.%ext%", "tests/resources/tmp", 1, false, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ QDir::toNativeSeparators("tests/resources/tmp/something.jpg"), Image::Size::Full, Image::SaveResult::AlreadyExistsMd5 }}, false);
			REQUIRE(detailsSpy.count() == 1);
			REQUIRE(QFile::exists(duplicate));
			REQUIRE(profile->metadataDatabase()->get(img->md5()).count() == 1);
			QFile::remove(duplicate + ".xmp");
		}

		SECTION("An ignored MD5 duplicate updates an existing XMP and can rebuild it after a zero-byte write")
		{
			if (Exiftool::version().isEmpty()) {
				SKIP("Exiftool is not installed");
			}
			QTemporaryDir dir;
			REQUIRE(dir.isValid());
			settings->setValue("tempPathOverride", dir.path());
			settings->setValue("Save/md5DuplicatesSameDir", "ignore");
			settings->setValue("Save/MetadataExiftoolSidecar", "only");
			settings->setValue("Save/MetadataExiftoolSidecarNoExtension", true);
			settings->setValue("Save/MetadataExiftool/1/key", "XMP:Publisher");
			settings->setValue("Save/MetadataExiftool/1/value", "%websiteids:separator=;,unsafe%");
			const QString media = QDir::toNativeSeparators(dir.filePath("image.png"));
			const QString dest = QDir::toNativeSeparators(dir.filePath("image.jpg"));
			const QString sidecar = dir.filePath("image.xmp");
			createExisting(media);
			const QString before = getFileMd5(media);
			auto img = createImage(profile, site);
			MetadataDatabaseEntry other;
			other.md5 = img->md5();
			other.website = "other.example";
			other.id = "123";
			REQUIRE(profile->metadataDatabase()->save(other));
			REQUIRE(profile->getExiftool().start());
			REQUIRE(profile->getExiftool().setMetadata(sidecar, {{ "XMP:Publisher", "other.example:123" }}, false, true, Exiftool::SidecarFile::No));

			const auto update = [&]() {
				ImageDownloader downloader(profile, img, QStringList { dest }, 1, false, false);
				assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsMd5 }}, false);
				REQUIRE(getFileMd5(media) == before);
				REQUIRE(profile->metadataDatabase()->get(img->md5()).size() == 2);
				QFile xmp(sidecar);
				REQUIRE(xmp.open(QFile::ReadOnly));
				const auto data = xmp.readAll();
				REQUIRE(data.contains("other.example:123"));
				REQUIRE(data.contains(site->url().toUtf8() + ":7331"));
			};
			update();
			REQUIRE(QFile::resize(sidecar, 0));
			settings->setValue("Save/MetadataUpdateExisting", false);
			update();
		}

		SECTION("Skip loading details for a previously recorded post when refresh is off")
		{
			const bool alreadyFetched = GENERATE(false, true);
			CAPTURE(alreadyFetched);

			auto img = createImage(profile, site);
			QSignalSpy detailsSpy(img.data(), &Image::finishedLoadingTags);
			if (alreadyFetched) {
				REQUIRE(profile->metadataDatabase()->save(img->metadataDatabaseEntry()));
			}
			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/existing.jpg");
			createExisting(dest);

			ImageDownloader downloader(profile, img, "existing.jpg", "tests/resources/tmp", 1, false, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true);
			REQUIRE(detailsSpy.count() == (alreadyFetched ? 0 : 1));

			const QList<MetadataDatabaseEntry> entries = profile->metadataDatabase()->get(img->md5());
			REQUIRE(entries.count() == 1);
			REQUIRE(entries[0].tags.value("copyright") == (alreadyFetched ? QStringList() : QStringList("to_heart_2")));
			QFile::remove(dest + ".xmp");
		}

		SECTION("Skipped downloads fill missing gallery data without refreshing the post")
		{
			const QString mode = GENERATE(QString("disabled"), QString("old"), QString("duplicate"), QString("collision"), QString("database off"));
			CAPTURE(mode);
			settings->setValue("Save/MetadataDatabase", mode != "database off");
			settings->setValue("Save/MetadataUpdateExisting", mode != "disabled");
			settings->setValue("Save/MetadataRefresh", mode == "old");
			settings->setValue("Save/md5DuplicatesSameDir", "ignore");
			settings->setValue("Save/md5Duplicates", "ignore");
			auto img = createImage(profile, site, false, QDateTime::currentDateTime().addDays(-30));
			auto stored = img->metadataDatabaseEntry();
			stored.rating = "keep";
			stored.allTags = QStringList { "preserved" };
			REQUIRE(profile->metadataDatabase()->save(stored));
			const QMap<QString, QString> parent {
				{ "type", "gallery" }, { "id", "987" }, { "name", "Album" }, { "gallery_count", "8" }
			};
			img->setParentGallery(ImageFactory::build(site, parent, profile));
			QSignalSpy detailsSpy(img.data(), &Image::finishedLoadingTags);

			const bool duplicate = mode == "duplicate";
			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/existing.jpg");
			const QString path = duplicate ? QDir::toNativeSeparators("tests/resources/tmp/other.jpg") : dest;
			if (mode == "collision") {
				REQUIRE(QFile::copy("tests/resources/image_1x1.png", path));
			} else {
				createExisting(path);
			}
			const QDateTime modified = QFileInfo(path).lastModified();
			ImageDownloader downloader(profile, img, "existing.jpg", "tests/resources/tmp", 1, false, false, nullptr, true, false);
			const auto result = duplicate ? Image::SaveResult::AlreadyExistsMd5 : Image::SaveResult::AlreadyExistsDisk;
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, result }}, !duplicate, false, false, false);
			REQUIRE(detailsSpy.count() == 0);
			REQUIRE(QFileInfo(path).lastModified() == modified);
			REQUIRE_FALSE(QFile::exists(path + ".xmp"));
			if (mode != "collision" && mode != "database off") {
				stored.gallery = img->galleryMetadata();
				REQUIRE(stored.gallery.count == 8);
			}
			REQUIRE(profile->metadataDatabase()->get(img->md5()).first() == stored);
			REQUIRE(QFile::remove(path));
		}

		SECTION("Refreshing posts without a date uses the file date for the maximum age")
		{
			const bool recent = GENERATE(false, true);
			CAPTURE(recent);
			settings->setValue("Save/MetadataRefresh", true);
			settings->setValue("Save/MetadataRefreshMaxAge", 7);
			settings->remove("Save/MetadataExiftool"); // Don't load details as they would set a post date

			auto img = createImage(profile, site);
			REQUIRE(!img->createdAt().isValid());
			MetadataDatabaseEntry stored = img->metadataDatabaseEntry();
			stored.rating = "marker"; // Already fetched, and to know if the entry was updated
			REQUIRE(profile->metadataDatabase()->save(stored));
			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/existing.jpg");
			createExisting(dest);
			REQUIRE(setFileCreationDate(dest, QDateTime::currentDateTime().addDays(recent ? -2 : -30)));

			ImageDownloader downloader(profile, img, "existing.jpg", "tests/resources/tmp", 1, false, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true);
			REQUIRE((profile->metadataDatabase()->get(img->md5())[0].rating != QString("marker")) == recent);
		}

		SECTION("Restores the post date of the file after updating it")
		{
			settings->setValue("Save/keepDate", true);
			settings->remove("Save/MetadataExiftool"); // Don't load details as they would change the post date

			const QDateTime createdAt = QDateTime::currentDateTime().addDays(-10);
			auto img = createImage(profile, site, false, createdAt);
			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/existing.jpg");
			createExisting(dest);

			ImageDownloader downloader(profile, img, "existing.jpg", "tests/resources/tmp", 1, false, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true, false, false, false);
			REQUIRE(QFileInfo(dest).lastModified().toSecsSinceEpoch() == createdAt.toSecsSinceEpoch());
			REQUIRE(QFile::remove(dest));
		}

		SECTION("Keeps the file date when the post has no date")
		{
			// Write a token that doesn't need details (which would give a post date), into a real PNG so that Exiftool rewrites it
			settings->beginWriteArray("Save/MetadataExiftool");
			settings->setArrayIndex(0);
			settings->setValue("key", "XMP:Creator");
			settings->setValue("value", "%id%");
			settings->setArrayIndex(1);
			settings->setValue("key", "XMP:Description");
			settings->setValue("value", "%date:format=yyyy-MM-dd%");
			settings->endArray();

			auto img = createImage(profile, site);
			REQUIRE(!img->createdAt().isValid());
			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/existing.png");
			createExisting(dest);
			const QDateTime fileDate = QDateTime::currentDateTime().addDays(-30);
			REQUIRE(setFileCreationDate(dest, fileDate));
			#ifdef Q_OS_WIN
				QFile media(dest);
				REQUIRE(media.open(QIODevice::ReadWrite));
				const QDateTime created = fileDate.addDays(-1);
				REQUIRE(media.setFileTime(created, QFileDevice::FileBirthTime));
				media.close();
			#endif

			ImageDownloader downloader(profile, img, "existing.png", "tests/resources/tmp", 1, false, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true, false, false, false);
			REQUIRE(QFileInfo(dest).lastModified().toSecsSinceEpoch() == fileDate.toSecsSinceEpoch());

			#ifdef Q_OS_WIN
				REQUIRE(QFileInfo(dest).birthTime().toSecsSinceEpoch() == created.toSecsSinceEpoch());
			#endif

			// Make sure the metadata was actually written into the file, which resets its date
			// The post has no date, so the date in the metadata is the date of the file (the download date)
			if (!Exiftool::version().isEmpty()) {
				QProcess process;
				process.start("exiftool", { "-s3", "-XMP:Creator", "-XMP:Description", dest });
				REQUIRE(process.waitForFinished());
				const QStringList values = QString::fromUtf8(process.readAllStandardOutput()).trimmed().split('\n');
				REQUIRE(values.count() == 2);
				REQUIRE(values[0].trimmed() == QString("7331"));
				REQUIRE(values[1].trimmed() == fileDate.toString("yyyy-MM-dd"));
			}

			REQUIRE(QFile::remove(dest));
		}

		SECTION("A failed embedded write stays eligible when both outputs are required")
		{
			if (Exiftool::version().isEmpty()) {
				SKIP("Exiftool is not installed");
			}
			const QString mode = GENERATE(QString("both"), QString("on_error"));
			const QString operation = GENERATE(QString("existing"), QString("copy"), QString("staged"), QString("database only"));
			CAPTURE(mode, operation);
			const bool updates = operation != "database only";
			settings->setValue("Save/MetadataUpdateExisting", updates);
			settings->setValue("Save/MetadataExiftoolSidecar", mode);
			settings->setValue("Save/MetadataExiftool/1/value", "%id%");
			auto img = createImage(profile, site);
			QTemporaryDir dir;
			REQUIRE(dir.isValid());
			if (operation == "staged") {
				settings->setValue("tempPathOverride", dir.path());
			}
			settings->setValue("Save/md5DuplicatesSameDir", "copy");
			const QString source = QDir::toNativeSeparators(dir.filePath("invalid.jpg"));
			const bool existing = operation == "existing";
			const QString dest = existing ? source : QDir::toNativeSeparators(dir.filePath("copy.jpg"));
			QFile media(source);
			REQUIRE(media.open(QFile::WriteOnly));
			REQUIRE(media.write("invalid") == 7);
			media.close();
			profile->addMd5(img->md5(), source);

			ImageDownloader downloader(profile, img, QStringList { dest }, 1, false, false, nullptr, false);
			const auto expected = existing ? Image::SaveResult::AlreadyExistsDisk : Image::SaveResult::Copied;
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, expected }}, true);
			REQUIRE(QFile::remove(dest + ".xmp"));
			REQUIRE(profile->metadataDatabase()->get(img->md5()).isEmpty() == (updates && mode == "both"));
		}

		SECTION("Writes metadata in the temporary directory when one is set")
		{
			if (Exiftool::version().isEmpty()) {
				SKIP("Exiftool is not installed");
			}

			QDir workRoot("tests/resources/tmp-work");
			REQUIRE(workRoot.removeRecursively());
			REQUIRE(workRoot.mkpath("."));
			settings->setValue("tempPathOverride", workRoot.absolutePath());

			// Write a token that doesn't need details into a real PNG, both in the file and in its sidecar
			settings->beginWriteArray("Save/MetadataExiftool");
			settings->setArrayIndex(0);
			settings->setValue("key", "XMP:Creator");
			settings->setValue("value", "%id%");
			settings->endArray();
			settings->setValue("Save/MetadataExiftoolSidecar", "both");

			auto img = createImage(profile, site);
			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/existing.png");
			const QString sidecar = dest + ".xmp";
			createExisting(dest);

			// Exiftool writing next to the file ("<file>_exiftool_tmp") would fail, since a directory is in the way
			const QString blocking = dest + "_exiftool_tmp";
			REQUIRE(QDir(blocking).removeRecursively());
			REQUIRE(QDir().mkdir(blocking));

			ImageDownloader downloader(profile, img, "existing.png", "tests/resources/tmp", 1, false, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true, false, false, false);
			settings->remove("tempPathOverride");
			REQUIRE(QDir().rmdir(blocking));

			for (const QString &file : { dest, sidecar }) {
				QProcess process;
				process.start("exiftool", { "-s3", "-XMP:Creator", file });
				REQUIRE(process.waitForFinished());
				REQUIRE(QString::fromUtf8(process.readAllStandardOutput()).trimmed() == QString("7331"));
			}

			// Nothing is left behind in the temporary directory
			REQUIRE(workRoot.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
			REQUIRE(workRoot.removeRecursively());
			REQUIRE(QFile::remove(dest));
			REQUIRE(QFile::remove(sidecar));
		}

		SECTION("Posts without a date use the oldest date of the other sources")
		{
			settings->setValue("Save/fileDate", "original");
			settings->remove("Save/MetadataExiftool"); // Don't load details as they would give a post date

			const QDateTime olderDate = QDateTime::currentDateTime().addDays(-30);
			MetadataDatabaseEntry gelbooru;
			gelbooru.md5 = "1bc29b36f623ba82aaf6724fd3b16718";
			gelbooru.website = "gelbooru.com";
			gelbooru.id = "5680029";
			gelbooru.date = olderDate;
			REQUIRE(profile->metadataDatabase()->save(gelbooru));

			SECTION("For the file date")
			{
				auto img = createImage(profile, site);
				REQUIRE(!img->createdAt().isValid());
				const QString dest = QDir::toNativeSeparators("tests/resources/tmp/existing.jpg");
				createExisting(dest);

				ImageDownloader downloader(profile, img, "existing.jpg", "tests/resources/tmp", 1, false, false, nullptr, true, false);
				assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true, false, false, false);
				REQUIRE(QFileInfo(dest).lastModified().toSecsSinceEpoch() == olderDate.toSecsSinceEpoch());
				REQUIRE(QFile::remove(dest));
			}

			SECTION("For the maximum age")
			{
				settings->setValue("Save/MetadataRefresh", true);
				settings->setValue("Save/MetadataRefreshMaxAge", 7);

				// The search omits the current post date. Prefer its stored date over the older cross-post.
				const bool recent = GENERATE(true, false);
				auto img = createImage(profile, site);
				MetadataDatabaseEntry stored = img->metadataDatabaseEntry();
				if (recent) {
					stored.date = QDateTime::currentDateTime().addDays(-2);
				}
				stored.rating = "marker";
				REQUIRE(profile->metadataDatabase()->save(stored));
				const QString dest = QDir::toNativeSeparators("tests/resources/tmp/existing.jpg");
				createExisting(dest);

				ImageDownloader downloader(profile, img, "existing.jpg", "tests/resources/tmp", 1, false, false, nullptr, true, false);
				assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true);
				const QList<MetadataDatabaseEntry> entries = profile->metadataDatabase()->get(img->md5());
				REQUIRE(entries.count() == 2);
				REQUIRE((entries[1].rating != QString("marker")) == recent);
			}
		}

		SECTION("Writes the tags of all known sources to the XMP sidecar")
		{
			if (Exiftool::version().isEmpty()) {
				SKIP("Exiftool is not installed");
			}

			// Write all the merged tags as a list, only in the sidecar file since the test image is not a real JPEG
			// The copyright requires typed tags, so it forces loading the latest details of the post
			settings->beginWriteArray("Save/MetadataExiftool");
			settings->setArrayIndex(0);
			settings->setValue("key", "XMP:Subject");
			settings->setValue("value", "%merged_all:separator=;%");
			settings->setArrayIndex(1);
			settings->setValue("key", "XMP:Creator");
			settings->setValue("value", "%copyright%");
			settings->endArray();
			settings->setValue("Save/MetadataExiftoolSidecar", "only");

			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/existing.jpg");
			const QString sidecar = dest + ".xmp";
			const auto readSubjects = [&sidecar]() {
				QProcess process;
				process.start("exiftool", { "-s3", "-sep", ";", "-XMP:Subject", sidecar });
				REQUIRE(process.waitForFinished());
				QStringList subjects = QString::fromUtf8(process.readAllStandardOutput()).trimmed().split(';', Qt::SkipEmptyParts);
				for (QString &subject : subjects) {
					subject = subject.trimmed().replace('_', ' ');
				}
				return subjects;
			};
			const auto update = [&]() {
				auto img = createImage(profile, site);
				createExisting(dest);
				ImageDownloader downloader(profile, img, "existing.jpg", "tests/resources/tmp", 1, false, false, nullptr, true, false);
				assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true);
				return img;
			};

			// Another website already has data about this file
			MetadataDatabaseEntry gelbooru;
			gelbooru.md5 = "1bc29b36f623ba82aaf6724fd3b16718";
			gelbooru.website = "gelbooru.com";
			gelbooru.id = "5680029";
			gelbooru.tags.insert("general", { "tag4" });
			gelbooru.allTags = QStringList { "tag4" };
			REQUIRE(profile->metadataDatabase()->save(gelbooru));

			// The sidecar contains the tags of both websites
			auto img = update();
			REQUIRE(QFile::exists(sidecar));
			QStringList subjects = readSubjects();
			CAPTURE(subjects);
			REQUIRE(subjects.contains("tag4"));
			REQUIRE(subjects.contains("to heart 2"));
			REQUIRE(!subjects.contains("tag1")); // Tags from the search results are replaced by the latest ones
			REQUIRE(profile->metadataDatabase()->get(img->md5()).count() == 2);

			// Updating again replaces the list instead of appending to it
			REQUIRE(profile->metadataDatabase()->remove(img->md5()));
			update();
			subjects = readSubjects();
			REQUIRE(!subjects.contains("tag4"));
			REQUIRE(subjects.contains("to heart 2"));
			REQUIRE(subjects.count() == QSet<QString>(subjects.begin(), subjects.end()).count());
			REQUIRE(!QFile::exists(sidecar + "_original")); // No backup of the previous sidecar file

			QFile::remove(sidecar);
		}

		SECTION("New posts are always updated once, then only refreshed while recent")
		{
			// Not fetched yet from this website: always updated, even if old
			// Already fetched: only updated again if refreshing is enabled and the post is recent
			const bool alreadyFetched = GENERATE(false, true);
			const bool refresh = GENERATE(false, true);
			const bool recent = GENERATE(false, true);
			CAPTURE(alreadyFetched, refresh, recent);
			settings->setValue("Save/MetadataRefresh", refresh);
			settings->setValue("Save/MetadataRefreshMaxAge", 7);
			settings->remove("Save/MetadataExiftool"); // Don't load details as they would change the post date

			const QDateTime createdAt = QDateTime::currentDateTime().addDays(recent ? -2 : -30);
			auto img = createImage(profile, site, false, createdAt);
			if (alreadyFetched) {
				MetadataDatabaseEntry stored = img->metadataDatabaseEntry();
				stored.rating = "marker"; // To know if the entry was updated
				REQUIRE(profile->metadataDatabase()->save(stored));
			}
			const QString dest = QDir::toNativeSeparators("tests/resources/tmp/existing.jpg");
			createExisting(dest);

			ImageDownloader downloader(profile, img, "existing.jpg", "tests/resources/tmp", 1, false, false, nullptr, true, false);
			assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::AlreadyExistsDisk }}, true);

			const bool shouldUpdate = !alreadyFetched || (refresh && recent);
			const QList<MetadataDatabaseEntry> entries = profile->metadataDatabase()->get(img->md5());
			REQUIRE(entries.count() == 1);
			REQUIRE((entries[0].rating != QString("marker")) == shouldUpdate);
		}
	}

	SECTION("File date of new downloads")
	{
		QSettings *settings = profile->getSettings();
		settings->setValue("Save/MetadataDatabase", true);

		const QDateTime sourceDate = QDateTime::currentDateTime().addDays(-10);
		const QDateTime originalDate = QDateTime::currentDateTime().addDays(-100);
		MetadataDatabaseEntry gelbooru;
		gelbooru.md5 = "1bc29b36f623ba82aaf6724fd3b16718";
		gelbooru.website = "gelbooru.com";
		gelbooru.id = "5680029";
		gelbooru.date = originalDate;
		REQUIRE(profile->metadataDatabase()->save(gelbooru));

		const QString mode = GENERATE(QString("original"), QString("source"), QString("download"));
		CAPTURE(mode);
		settings->setValue("Save/fileDate", mode);

		auto img = createImage(profile, site, false, sourceDate);
		const QString dest = QDir::toNativeSeparators("tests/resources/tmp/out.jpg");
		ImageDownloader downloader(profile, img, "out.jpg", "tests/resources/tmp", 1, false, false, nullptr, false, false);
		assertDownload(profile, img, &downloader, {{ dest, Image::Size::Full, Image::SaveResult::Saved }}, true, false, false, false);

		const qint64 fileDate = QFileInfo(dest).lastModified().toSecsSinceEpoch();
		if (mode == "original") {
			REQUIRE(fileDate == originalDate.toSecsSinceEpoch());
		} else if (mode == "source") {
			REQUIRE(fileDate == sourceDate.toSecsSinceEpoch());
		} else {
			REQUIRE(fileDate >= QDateTime::currentDateTime().addDays(-1).toSecsSinceEpoch());
		}
		REQUIRE(QFile::remove(dest));
	}

	SECTION("Fix extension from header")
	{
		profile->getSettings()->setValue("Save/headerDetection", true);

		auto img = createImage(profile, site);
		ImageDownloader downloader(profile, img, "out.jpg", "tests/resources/tmp", 1, false, false, nullptr, false, false);

		QList<ImageSaveResult> expected;
		expected.append({ QDir::toNativeSeparators("tests/resources/tmp/out.png"), Image::Size::Full, Image::SaveResult::Saved });

		assertDownload(profile, img, &downloader, expected, true);
	}
}


// Requires FFmpeg with the ugoira encoders and FFprobe.
TEST_CASE("Retry ugoira conversion from disk", "[.ffmpeg]")
{
	const QString format = GENERATE(QString("gif"), QString("webm"), QString("apng"), QString("webp"), QString("mkv"));
	enum class Mode { KeepZip, DeleteZip, ReplaceOutput };
	const auto mode = GENERATE(Mode::KeepZip, Mode::DeleteZip, Mode::ReplaceOutput);
	const bool removeZip = mode != Mode::KeepZip;
	const bool replace = mode == Mode::ReplaceOutput;
	CAPTURE(format, removeZip, replace);
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");
	const QScopedPointer<Profile> profile(makeProfile());
	auto *settings = profile->getSettings();
	settings->setValue("source_1", "json");
	settings->setValue("source_2", "xml");
	settings->setValue("Save/ConvertUgoira", true);
	settings->setValue("Save/ConvertUgoiraFormat", format);
	settings->setValue("Save/ConvertUgoiraDeleteOriginal", removeZip);
	settings->setValue("Save/ConvertUgoiraOverwrite", replace);
	settings->setValue("Save/md5DuplicatesSameDir", "ignore");
	Site *site = profile->getSites().value("danbooru.donmai.us");
	REQUIRE(site != nullptr);
	site->loadConfig();
	REQUIRE(site->detailsApi() == nullptr);

	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	QImage frame(32, 32, QImage::Format_RGB32);
	frame.fill(Qt::red);
	REQUIRE(frame.save(dir.filePath("red.png")));
	frame.fill(Qt::blue);
	REQUIRE(frame.save(dir.filePath("blue.png")));
	const QString zip = QDir::toNativeSeparators(dir.filePath("out.7331.zip"));
	const QString target = QDir::toNativeSeparators(dir.filePath("out.7331." + format));
	// A conversion to a different format must not suppress the selected one.
	const QString other = dir.filePath(format == "webp" ? "out.7331.gif" : "out.7331.webp");
	REQUIRE(QFile::copy(dir.filePath("red.png"), other));
	if (replace) {
		REQUIRE(QFile::copy(dir.filePath("blue.png"), target));
	}
	REQUIRE(createZip(zip, {{ dir.filePath("red.png"), "000000.png" }, { dir.filePath("blue.png"), "000001.png" }}));
	QFile file(zip);
	REQUIRE(file.open(QFile::ReadOnly));
	const QString md5 = QCryptographicHash::hash(file.readAll(), QCryptographicHash::Md5).toHex();
	file.close();

	QMap<QString, QString> details {
		{ "id", "7331" },
		{ "file_url", "https://test.com/img/animation.zip" },
		{ "md5", md5 },
	};
	// Exercise an unverified ZIP without adding another FFmpeg invocation.
	const bool verified = format != "gif" || mode != Mode::KeepZip;
	if (!verified) {
		details.remove("md5");
	}
	auto img = ImageFactory::build(site, details, profile.data());
	if (removeZip) {
		profile->addMd5(md5, zip);
	}
	const bool databaseEnabled = format == "gif";
	const bool checkSidecar = (databaseEnabled || (format == "webm" && !removeZip)) && !Exiftool::version().isEmpty();
	if (checkSidecar) {
		settings->setValue("Save/MetadataDatabase", databaseEnabled);
		settings->setValue("Save/MetadataUpdateExisting", replace);
		settings->setValue("Save/MetadataExiftoolExtensions", "gif webm");
		settings->setValue("Save/MetadataExiftoolSidecar", "only");
		settings->beginWriteArray("Save/MetadataExiftool");
		settings->setArrayIndex(0);
		settings->setValue("key", "XMP:Creator");
		settings->setValue("value", "%id%");
		settings->endArray();
		if (replace) {
			REQUIRE(profile->metadataDatabase()->save(img->metadataDatabaseEntry()));
		}
	}
	// Neither timestamp is on the default 40 ms grid. GIF must round the
	// cumulative 185 ms to 190 ms, including the final frame.
	QFile metadata(dir.filePath("timings.json"));
	REQUIRE(metadata.open(QFile::WriteOnly));
	REQUIRE(metadata.write(R"({"media_metadata":{"metadata":{"Ugoira:FrameDelays":[73,112]}}})") > 0);
	metadata.close();
	CustomNetworkAccessManager::NextFiles.enqueue(metadata.fileName());
	ImageDownloader downloader(profile.data(), img, "out.%id%.%ext%", dir.path(), 1, true, false);
	assertDownload(profile.data(), img, &downloader, {{ target, Image::Size::Full, Image::SaveResult::Saved }}, true, false, false, false);
	REQUIRE(img->savePath() == target);
	REQUIRE(QFile::exists(other));
	REQUIRE(QFile::exists(zip) == !removeZip);
	REQUIRE(profile->md5Exists(md5).contains(target));
	REQUIRE_FALSE(profile->md5Exists(md5).contains(zip));
	if (checkSidecar) {
		const bool expected = databaseEnabled && verified;
		REQUIRE((QFileInfo(target + ".xmp").size() > 0) == expected);
		REQUIRE(profile->metadataDatabase()->exists(site->url(), "7331", md5) == expected);
	}

	if (format == "webp") {
		QFile webp(target);
		REQUIRE(webp.open(QFile::ReadOnly));
		const QByteArray bytes = webp.readAll();
		const auto first = bytes.indexOf("ANMF");
		const auto last = bytes.lastIndexOf("ANMF");
		REQUIRE(first > 0);
		REQUIRE(last > first);
		REQUIRE(bytes.mid(first + 20, 3) == QByteArray::fromHex("490000"));
		REQUIRE(bytes.mid(last + 20, 3) == QByteArray::fromHex("700000"));
	} else {
		QProcess probe;
		probe.start("ffprobe", { "-v", "error", "-show_entries", "packet=pts_time,duration_time", "-of", "csv=p=0", target });
		REQUIRE(probe.waitForFinished());
		REQUIRE(probe.exitCode() == 0);
		const QByteArray expected = format == "gif" ? "0.000000,0.070000\n0.070000,0.120000" : "0.000000,0.073000\n0.073000,0.112000";
		REQUIRE(probe.readAllStandardOutput().replace("\r", "").trimmed() == expected);
	}
}
