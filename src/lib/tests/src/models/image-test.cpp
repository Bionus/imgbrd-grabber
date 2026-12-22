#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QScopedPointer>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include "custom-network-access-manager.h"
#include "downloader/extension-rotator.h"
#include "filename/filename.h"
#include "loader/token.h"
#include "models/image.h"
#include "models/image-factory.h"
#include "models/metadata-database/metadata-database.h"
#include "models/profile.h"
#include "models/site.h"
#include "models/source.h"
#include "tags/tag.h"
#include "catch.h"
#include "source-helpers.h"


TEST_CASE("Image")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");

	// Make tmp dir if not already existing
	QDir tmp("tests/resources/");
	if (!tmp.exists("tmp")) {
		tmp.mkdir("tmp");
	}

	QFile::remove("tests/resources/md5s.txt");

	QMap<QString, QString> details;
	details["md5"] = "1bc29b36f623ba82aaf6724fd3b16718";
	details["ext"] = "jpg";
	details["author"] = "superauthor";
	details["status"] = "tested";
	details["filename"] = "";
	details["folder"] = "";
	details["search"] = "testing well";
	details["id"] = "7331";
	details["score"] = "21";
	details["parent_id"] = "1337";
	details["file_size"] = "1234567";
	details["creator_id"] = "1234";
	details["has_children"] = "true";
	details["has_note"] = "true";
	details["has_comments"] = "true";
	details["file_url"] = "https://test.com/img/oldfilename.jpg?123456";
	details["sample_url"] = "https://test.com/sample/oldfilename.jpg";
	details["preview_url"] = "https://test.com/preview/oldfilename.jpg";
	details["page_url"] = "/posts/7331";
	details["width"] = "800";
	details["height"] = "600";
	details["source"] = "https://google.com/toto/toto.jpg";
	details["tags_general"] = "tag1 tag2 tag3 ";
	details["tags_artist"] = "artist1 ";
	details["tags_copyright"] = "copyright1 copyright2 ";
	details["tags_character"] = "character1 character2 ";
	details["tags_model"] = "model1 ";
	details["created_at"] = "1471513944";
	details["rating"] = "safe";
	details["file_size"] = "358400";
	details["file_size"] = "358400";

	const QScopedPointer<Profile> pProfile(makeProfile());
	auto *profile = pProfile.data();

	auto *settings = profile->getSettings();
	settings->setValue("Coloring/Fonts/artists", ",8.25,-1,5,50,0,0,0,0,0");
	settings->setValue("Coloring/Fonts/copyrights", ",8.25,-1,5,50,0,0,0,0,0");
	settings->setValue("Coloring/Fonts/characters", ",8.25,-1,5,50,0,0,0,0,0");
	settings->setValue("Coloring/Fonts/generals", ",8.25,-1,5,50,0,0,0,0,0");
	settings->setValue("Save/md5Duplicates", "save");
	settings->setValue("Save/md5DuplicatesSameDir", "save");

	Site *site = profile->getSites().value("danbooru.donmai.us");
	REQUIRE(site != nullptr);

	auto img = ImageFactory::build(site, details, profile);

	SECTION("Constructor")
	{
		QSharedPointer<Image> img;

		// Default
		img = QSharedPointer<Image>(new Image());
		REQUIRE(img->url() == QUrl());

		// Without parent site
		img = ImageFactory::build(nullptr, details, profile);
		REQUIRE(static_cast<int>(img->id()) == 0);

		// With a given page URL
		details["page_url"] = "https://test.com/view/7331";
		img = ImageFactory::build(site, details, profile);
		REQUIRE(img->pageUrl().toString() == QString("https://test.com/view/7331"));

		// CreatedAt from ISO time
		details.remove("created_at");
		details["date"] = "2016-08-26T16:26:30+01:00";
		img = ImageFactory::build(site, details, profile);
		REQUIRE(img->createdAt().toString("yyyy-MM-dd HH:mm:ss") == QString("2016-08-26 16:26:30"));
	}

	SECTION("Extension rotation")
	{
		settings->setValue("extensionRotationStatic", QStringList { "jpg", "png" });
		settings->setValue("extensionRotationAnimated", QStringList { "gif", "apng" });
		settings->setValue("extensionRotationVideo", QStringList { "mp4", "webm" });

		const auto &[ext, tags, expected] = GENERATE(Catch::Generators::table<QString, QString, QString>({
			{ "jpg", "", "png" },
			{ "gif", "animated", "apng" },
			{ "mp4", "", "webm" },
			{ "webm", "", "mp4" },
			{ "webm", "animated", "mp4" },
		}));
		CAPTURE(ext, tags);

		details["ext"] = ext;
		details["file_url"] = "https://test.com/img/file." + ext;
		details["tags_general"] = tags;
		img = ImageFactory::build(site, details, profile);

		REQUIRE(img->extensionRotator()->next() == expected);
		REQUIRE(img->extensionRotator()->next().isEmpty());
	}

	SECTION("Copy")
	{
		Image clone = *img;

		REQUIRE(clone.tokens(profile) == img->tokens(profile));
		REQUIRE(clone.parentSite() == img->parentSite());
		REQUIRE(clone.parentUrl() == img->parentUrl());
	}

	SECTION("HTML-encoded name")
	{
		details["name"] = "Tom&#x20;&amp;&#x20;Jerry";
		img = ImageFactory::build(site, details, profile);
		REQUIRE(img->name() == QString("Tom & Jerry"));

		QJsonObject json;
		img->write(json);
		json["name"] = "Rock&#x20;&amp;&#x20;Roll";

		Image restored(profile);
		REQUIRE(restored.read(json, profile->getSites()));
		REQUIRE(restored.name() == QString("Rock & Roll"));
	}

	SECTION("HasTag")
	{
		REQUIRE(img->hasTag("tag1"));
		REQUIRE(img->hasTag("character1"));
		REQUIRE(img->hasTag("tag2"));
		REQUIRE(!img->hasTag("tag7"));
		REQUIRE(!img->hasTag("copyright3"));
	}


	/*SECTION("Md5FromFile")
	{
		details.remove("md5");
		img = ImageFactory::build(site, details, profile);
		img->setSavePath("tests/resources/image_1x1.png");

		REQUIRE(img->md5() == QString("956ddde86fb5ce85218b21e2f49e5c50"));
	}*/

	SECTION("Value")
	{
		// Guess from image size
		REQUIRE(img->value() == 800 * 600);

		// Even with a tag, still use image size if possible
		details["tags_general"] = "lowres";
		img = ImageFactory::build(site, details, profile);
		REQUIRE(img->value() == 800 * 600);

		// Default value if nothing is given
		details.remove("width");
		details.remove("height");
		details["tags_general"] = "";
		img = ImageFactory::build(site, details, profile);
		REQUIRE(img->value() == 1200 * 900);

		details["tags_general"] = "incredibly_absurdres";
		img = ImageFactory::build(site, details, profile);
		REQUIRE(img->value() == 10000 * 10000);

		details["tags_general"] = "absurdres";
		img = ImageFactory::build(site, details, profile);
		REQUIRE(img->value() == 3200 * 2400);

		details["tags_general"] = "highres";
		img = ImageFactory::build(site, details, profile);
		REQUIRE(img->value() == 1600 * 1200);

		details["tags_general"] = "lowres";
		img = ImageFactory::build(site, details, profile);
		REQUIRE(img->value() == 500 * 500);
	}

	SECTION("LoadDetails")
	{
		// Load details
		QSignalSpy spy(img.data(), SIGNAL(finishedLoadingTags(Image::LoadTagsResult)));
		img->loadDetails();
		REQUIRE(spy.wait());

		// Compare result
		QList<Tag> tags = img->tags();
		REQUIRE(tags.count() == 26);
		REQUIRE(tags[0].text() == QString("to_heart_2"));
		REQUIRE(tags[0].type().name() == QString("copyright"));
		REQUIRE(tags[0].count() == 6100);
		REQUIRE(tags[1].text() == QString("kousaka_tamaki"));
		REQUIRE(tags[1].type().name() == QString("character"));
		REQUIRE(tags[1].count() == 2100);
		REQUIRE(tags[2].text() == QString("date_(senpen)"));
		REQUIRE(tags[2].type().name() == QString("artist"));
		REQUIRE(tags[2].count() == 256);
		REQUIRE(tags[3].text() == QString("1girl"));
		REQUIRE(tags[3].type().name() == QString("general"));
		REQUIRE(tags[3].count() == 2125000);
	}
	SECTION("Load ugoira frame delays without a details page")
	{
		settings->setValue("source_1", "json");
		site->loadConfig();
		REQUIRE(site->detailsApi() == nullptr);

		details.remove("page_url");
		details["ext"] = "zip";
		details["file_url"] = "https://test.com/img/animation.zip";
		img = ImageFactory::build(site, details, profile);
		REQUIRE(img->pageUrl().isEmpty());

		QSignalSpy spy(img.data(), &Image::finishedLoadingTags);
		img->loadDetails();
		REQUIRE(spy.count() == 1);
		REQUIRE(img->ugoiraFrameInformation().isEmpty());

		settings->setValue("Save/ConvertUgoira", true);
		spy.clear();
		img->loadDetails();
		img->loadDetails();
		REQUIRE(spy.isEmpty());
		REQUIRE(spy.wait());
		REQUIRE(spy.count() == 1);
		REQUIRE(spy.first().first().value<Image::LoadTagsResult>() == Image::LoadTagsResult::Ok);

		const auto frames = img->ugoiraFrameInformation();
		REQUIRE(frames.size() == 2);
		REQUIRE(frames[0].second == 40);
		REQUIRE(frames[1].second == 120);

		// Reuse the metadata on a later save.
		spy.clear();
		img->loadDetails();
		REQUIRE(spy.count() == 1);
	}
	SECTION("Changing the API while frame timings load does not use a stale endpoint")
	{
		settings->setValue("Save/ConvertUgoira", true);
		settings->setValue("source_1", "json");
		site->loadConfig();
		details["ext"] = "zip";
		details["file_url"] = "https://test.com/img/animation.zip";
		img = ImageFactory::build(site, details, profile);
		QSignalSpy spy(img.data(), &Image::finishedLoadingTags);
		img->loadUgoiraDetails();
		REQUIRE(spy.isEmpty());
		settings->setValue("source_1", "xml");
		site->loadConfig();
		REQUIRE(site->apiEndpoint("ugoira_details") == nullptr);
		REQUIRE(spy.wait());
		REQUIRE(spy.takeFirst().first().value<Image::LoadTagsResult>() == Image::LoadTagsResult::Error);
		img->loadUgoiraDetails();
		REQUIRE(spy.size() == 1);
		REQUIRE(spy.first().first().value<Image::LoadTagsResult>() == Image::LoadTagsResult::Ok);
	}

	SECTION("Retry ugoira metadata after loading the post")
	{
		QSignalSpy spy(img.data(), &Image::finishedLoadingTags);
		img->loadDetails();
		REQUIRE(spy.wait());

		img->setUrl(QUrl("https://test.com/img/animation.zip"));
		settings->setValue("Save/ConvertUgoira", true);
		CustomNetworkAccessManager::NextFiles.enqueue("404");
		img->loadDetails();
		REQUIRE(spy.wait());
		REQUIRE(spy.last().first().value<Image::LoadTagsResult>() == Image::LoadTagsResult::NetworkError);

		img->loadDetails();
		REQUIRE(spy.wait());
		REQUIRE(spy.last().first().value<Image::LoadTagsResult>() == Image::LoadTagsResult::Ok);
		REQUIRE(img->ugoiraFrameInformation().size() == 2);
	}
	SECTION("LoadDetailsAbort")
	{
		QSignalSpy spy(img.data(), SIGNAL(finishedLoadingTags(Image::LoadTagsResult)));
		img->loadDetails();
		img->abortTags();
		REQUIRE(!spy.wait(1000));
	}

	SECTION("LoadDetailsImageUrl")
	{
		details.remove("file_url");
		img = ImageFactory::build(site, details, profile);

		// Load details
		QSignalSpy spy(img.data(), SIGNAL(finishedLoadingTags(Image::LoadTagsResult)));
		img->loadDetails();
		REQUIRE(spy.wait());

		// Compare result
		REQUIRE(img->url().fileName() == QString("__kousaka_tamaki_to_heart_2_drawn_by_date_senpen__0cc748f006b9636f0c268250ea157995.jpg"));
	}

	SECTION("preSave")
	{
		SECTION("File already saved somewhere else")
		{
			const QString savePath = QDir::toNativeSeparators("tests/resources/tmp/7331.jpg");

			// Delete already existing
			QFile file(savePath);
			if (file.exists()) {
				file.remove();
			}

			img->setSavePath("tests/resources/image_1x1.png");
			Image::SaveResult res = img->preSave(savePath, Image::Size::Full);

			REQUIRE(res == Image::SaveResult::Saved);
			REQUIRE(file.exists());
			file.remove();
		}

		SECTION("Error when a file blocks the destination directory")
		{
			QTemporaryDir dir;
			REQUIRE(dir.isValid());
			REQUIRE(QFile::copy("tests/resources/image_1x1.png", dir.filePath("blocked")));
			const QString savePath = QDir::toNativeSeparators(dir.filePath("blocked/7331.jpg"));

			img->setSavePath("tests/resources/image_1x1.png");
			REQUIRE(img->preSave(savePath, Image::Size::Full) == Image::SaveResult::Error);
		}

		SECTION("Destination file already exists on disk")
		{
			const QString savePath = QDir::toNativeSeparators("tests/resources/tmp/7331.jpg");

			// Create file if not exists
			QFile file(savePath);
			REQUIRE(file.open(QFile::Truncate | QFile::WriteOnly));

			img->setSavePath("tests/resources/image_1x1.png");
			Image::SaveResult res = img->preSave(savePath, Image::Size::Full);

			REQUIRE(res == Image::SaveResult::AlreadyExistsDisk);
		}

		SECTION("MD5 duplicate actions (ignore, copy, move)")
		{
			const QString savePath = QDir::toNativeSeparators("tests/resources/tmp/7331.jpg");

			// Delete already existing
			QFile file(savePath);
			if (file.exists()) {
				file.remove();
			}

			img->setSavePath("tests/resources/image_1x1.png");
			Image::SaveResult res;

			QFile("tests/resources/image_1x1.png").copy("tests/resources/tmp/source.png");
			profile->addMd5(img->md5(), "tests/resources/tmp/source.png");

			settings->setValue("Save/md5Duplicates", "ignore");
			settings->setValue("Save/md5DuplicatesSameDir", "ignore");
			res = img->preSave(savePath, Image::Size::Full);
			REQUIRE(res == Image::SaveResult::AlreadyExistsMd5);
			REQUIRE(!file.exists());

			settings->setValue("Save/md5Duplicates", "copy");
			settings->setValue("Save/md5DuplicatesSameDir", "copy");
			res = img->preSave(savePath, Image::Size::Full);
			REQUIRE(res == Image::SaveResult::Copied);
			REQUIRE(file.exists());
			REQUIRE(QFile("tests/resources/tmp/source.png").exists());
			file.remove();

			settings->setValue("Save/md5Duplicates", "move");
			settings->setValue("Save/md5DuplicatesSameDir", "move");
			res = img->preSave(savePath, Image::Size::Full);
			REQUIRE(res == Image::SaveResult::Moved);
			REQUIRE(file.exists());
			REQUIRE(!QFile("tests/resources/tmp/source.png").exists());
			file.remove();
		}
	}

	/*SECTION("SaveLog")
	{
		// Delete already existing
		QFile file("tests/resources/tmp/7331.jpg");
		if (file.exists()) {
			file.remove();
		}
		QFile logFile("tests/resources/tmp/savelog.txt");
		if (logFile.exists()) {
			logFile.remove();
		}

		settings->setValue("LogFiles/0/locationType", 1);
		settings->setValue("LogFiles/0/uniquePath", logFile.fileName());
		settings->setValue("LogFiles/0/content", "id: %id%");

		img->setSavePath("tests/resources/image_1x1.png");
		QMap<QString, Image::SaveResult> res = img->save(QString("%id%.%ext%"), QString("tests/resources/tmp/"));

		REQUIRE(res.count() == 1);
		REQUIRE(res.first() == Image::SaveResult::Saved);
		REQUIRE(file.exists());
		REQUIRE(logFile.exists());

		REQUIRE(logFile.open(QFile::ReadOnly | QFile::Text));
		REQUIRE(QString(logFile.readAll()) == QString("id: 7331"));
		logFile.close();

		file.remove();
		logFile.remove();

		settings->remove("LogFiles/0/locationType");
		settings->remove("LogFiles/0/uniquePath");
		settings->remove("LogFiles/0/content");
	}*/

	SECTION("SetUrl")
	{
		QUrl url("https://google.fr");

		REQUIRE(img->url() != url);
		img->setUrl(url);
		REQUIRE(img->url() == url);
	}

	SECTION("GrabberFavoritedToken")
	{
		auto tokens = img->tokens(profile);
		REQUIRE(!tokens["grabber"].value().toStringList().contains("favorited"));

		Favorite fav("tag2");
		profile->addFavorite(fav);
		img->refreshTokens();
		tokens = img->tokens(profile);
		REQUIRE(tokens["grabber"].value().toStringList().contains("favorited"));
		profile->removeFavorite(fav);
	}

	SECTION("Known sources tokens")
	{
		SECTION("Gallery metadata uses the parent date and the image position")
		{
			settings->setValue("Save/MetadataDatabase", true);
			const QMap<QString, QString> parent {
				{ "type", "gallery" }, { "id", "789" }, { "name", "A &amp; B" }, { "position", "16" },
				{ "gallery_count", "12" }, { "date", "2025-01-01T00:15:00+09:00" }
			};
			details["position"] = "3";
			img = ImageFactory::build(site, details, profile);
			img->setParentGallery(ImageFactory::build(site, parent, profile));
			const Image copy(*img);
			const auto entry = copy.metadataDatabaseEntry();
			REQUIRE(entry.gallery.id == "789");
			REQUIRE(entry.gallery.name == "A & B");
			REQUIRE(entry.gallery.date != entry.date);
			REQUIRE(entry.gallery.position == 3);
			REQUIRE(entry.gallery.count == 12);
			img->saveToMetadataDatabase();

			// A later search outside the gallery can still write the same metadata.
			auto standalone = ImageFactory::build(site, details, profile);
			REQUIRE(standalone->galleryMetadata().isEmpty());
			REQUIRE_FALSE(standalone->tokens(profile).contains("gallery"));
			const Filename format("%gallery.date:format=yyyy%/%gallery.date:format=MM%/%gallery.id%/%gallery.position:length=3%-%gallery.count:length=3% %gallery.name%");
			REQUIRE(format.path(standalone->metadataTokens(), profile, "", 0, Filename::Complex) == QStringList("2025/01/789/003-012 A & B"));
			standalone->saveToMetadataDatabase();
			REQUIRE(profile->metadataDatabase()->get(img->md5()).first().gallery == entry.gallery);

			// A different parent has no date, page count or page position. Its search rank must not leak in.
			details.remove("position");
			auto other = ImageFactory::build(site, details, profile);
			other->setParentGallery(ImageFactory::build(site, { { "type", "gallery" }, { "id", "456" }, { "position", "16" } }, profile));
			const Filename conditional("%gallery.id%<%gallery.date%><%gallery.position%><%gallery.count%>");
			REQUIRE(conditional.path(other->metadataTokens(), profile) == QStringList("456"));

			settings->setValue("Save/MetadataDatabase", false);
			REQUIRE_FALSE(standalone->metadataTokens().contains("gallery"));
		}

		SECTION("A single-image work uses its own data and always starts at one")
		{
			details["position"] = "19";
			details["gallery_count"] = "1";
			details["name"] = "Single";
			img = ImageFactory::build(site, details, profile);
			const auto entry = img->metadataDatabaseEntry();
			REQUIRE(entry.gallery.id == entry.id);
			REQUIRE(entry.gallery.name == "Single");
			REQUIRE(entry.gallery.date == entry.date);
			REQUIRE(entry.gallery.position == 1);
			REQUIRE(entry.gallery.count == 1);
		}

		SECTION("Without the metadata database")
		{
			img = ImageFactory::build(site, details, profile);
			REQUIRE(img->token<QStringList>("websites") == QStringList("danbooru.donmai.us"));
			REQUIRE(img->token<QStringList>("websiteids") == QStringList("danbooru.donmai.us:7331"));
			REQUIRE(img->token<QStringList>("merged_artist") == QStringList("artist1"));
		}

		SECTION("With the metadata database")
		{
			settings->setValue("Save/MetadataDatabase", true);

			MetadataDatabaseEntry gelbooru;
			gelbooru.md5 = "1bc29b36f623ba82aaf6724fd3b16718";
			gelbooru.website = "gelbooru.com";
			gelbooru.id = "5680029";
			gelbooru.rating = "questionable";
			gelbooru.tags.insert("artist", { "artist2", "artist1" });
			gelbooru.tags.insert("general", { "tag4" });
			gelbooru.allTags = QStringList { "artist2", "artist1", "tag4" };
			REQUIRE(profile->metadataDatabase()->save(gelbooru));

			img = ImageFactory::build(site, details, profile);
			REQUIRE(img->token<QStringList>("websites") == QStringList({ "gelbooru.com", "danbooru.donmai.us" }));
			REQUIRE(img->token<QStringList>("websiteids") == QStringList({ "gelbooru.com:5680029", "danbooru.donmai.us:7331" }));
			const Site *gelbooruSite = profile->getSites().value("gelbooru.com"); // Depends on the sites set up by other tests
			REQUIRE(img->token<QStringList>("websitenames") == QStringList({ gelbooruSite != nullptr ? gelbooruSite->name() : QString("gelbooru.com"), site->name() }));
			REQUIRE(img->token<QStringList>("merged_artist") == QStringList({ "artist2", "artist1" }));
			REQUIRE(img->token<QStringList>("merged_general") == QStringList({ "tag4", "tag1", "tag2", "tag3" }));

			// Every tag type token (the ones with tag settings) has a merged version
			const QMap<QString, Token> tokens = img->tokens(profile);
			for (auto it = tokens.constBegin(); it != tokens.constEnd(); ++it) {
				if (!it.key().startsWith("merged_") && !it.value().whatToDoDefault().isEmpty()) {
					CAPTURE(it.key());
					REQUIRE(MetadataDatabase::TagTypes.contains(it.key()));
					REQUIRE(tokens.contains("merged_" + it.key()));
				}
			}
			REQUIRE(img->token<QStringList>("merged_all").count("artist1") == 1);
			REQUIRE(img->token<QStringList>("merged_all").contains("copyright1"));
			const QString filtered = Filename("%merged_all:ignorenamespace=general artist,includenamespace,unsafe,separator=+%").path(*img, profile, "", 0, Filename::Complex).first();
			REQUIRE(filtered.contains("copyright:copyright1"));
			REQUIRE(!filtered.contains("artist1"));
			REQUIRE(!filtered.contains("tag1"));
			REQUIRE(Filename("%merged_general:includenamespace,unsafe,separator=+%").path(*img, profile, "", 0, Filename::Complex) == QStringList("general:tag4+general:tag1+general:tag2+general:tag3"));
			REQUIRE(img->token<QStringList>("merged_rating").count() == 2);
			REQUIRE(img->token<QStringList>("merged_rating").first() == QString("questionable"));

			// The current post is included only once after saving it.
			REQUIRE(profile->metadataDatabase()->save(img->metadataDatabaseEntry()));
			img = ImageFactory::build(site, details, profile);
			REQUIRE(img->token<QStringList>("websiteids") == QStringList({ "gelbooru.com:5680029", "danbooru.donmai.us:7331" }));
		}

		SECTION("Known tag types are kept if the current tags have none")
		{
			settings->setValue("Save/MetadataDatabase", true);
			img->saveToMetadataDatabase();

			for (const QString &key : details.keys()) {
				if (key.startsWith("tags_")) {
					details.remove(key);
				}
			}
			details["tags"] = "artist1 tag1";
			img = ImageFactory::build(site, details, profile);
			REQUIRE(img->metadataDatabaseEntry().tags.isEmpty());
			REQUIRE(img->token<QStringList>("merged_artist") == QStringList("artist1"));
			REQUIRE(img->token<QStringList>("merged_copyright").isEmpty());

			img->saveToMetadataDatabase();
			const QList<MetadataDatabaseEntry> entries = profile->metadataDatabase()->get(img->md5());
			REQUIRE(entries.count() == 1);
			REQUIRE(entries[0].tags.value("artist") == QStringList("artist1"));
			REQUIRE(entries[0].tags.value("general") == QStringList("tag1"));
			REQUIRE(!entries[0].tags.contains("copyright"));
			REQUIRE(entries[0].allTags == QStringList({ "artist1", "tag1" }));

			// A new type takes precedence without losing the known type of the other tag.
			img->setTags({ Tag("artist1", "character"), Tag("tag1") });
			REQUIRE(img->token<QStringList>("merged_artist").isEmpty());
			REQUIRE(img->token<QStringList>("merged_character") == QStringList("artist1"));
			REQUIRE(img->token<QStringList>("merged_general") == QStringList("tag1"));

			img->setTags({ Tag("artist1", "studio") });
			REQUIRE(img->token<QStringList>("merged_artist").isEmpty());
			img->saveToMetadataDatabase();
			REQUIRE_FALSE(profile->metadataDatabase()->get(img->md5()).first().tags.contains("artist"));
		}

		SECTION("Website names use the profile, or the URL for unknown websites")
		{
			settings->setValue("Save/MetadataDatabase", true);

			MetadataDatabaseEntry unknown;
			unknown.md5 = "1bc29b36f623ba82aaf6724fd3b16718";
			unknown.website = "unknown.example";
			unknown.id = "1";
			REQUIRE(profile->metadataDatabase()->save(unknown));

			img = ImageFactory::build(site, details, profile);
			REQUIRE(img->token<QStringList>("websitenames") == QStringList({ "unknown.example", site->name() }));
		}

		SECTION("Dates")
		{
			const QDateTime sourceDate = QDateTime::fromSecsSinceEpoch(1471513944, Qt::UTC);
			const QDateTime olderDate(QDate(2010, 1, 2), QTime(3, 4, 5), Qt::UTC);

			MetadataDatabaseEntry gelbooru;
			gelbooru.md5 = "1bc29b36f623ba82aaf6724fd3b16718";
			gelbooru.website = "gelbooru.com";
			gelbooru.id = "5680029";
			gelbooru.date = olderDate;
			REQUIRE(profile->metadataDatabase()->save(gelbooru));

			SECTION("The original date is the oldest of all known sources")
			{
				const bool database = GENERATE(false, true);
				CAPTURE(database);
				settings->setValue("Save/MetadataDatabase", database);
				img = ImageFactory::build(site, details, profile);

				const QDateTime expected = database ? olderDate : sourceDate;
				REQUIRE(img->createdAt() == sourceDate);
				REQUIRE(img->metadataDate(profile, false) == expected);
				REQUIRE(img->token<QDateTime>("merged_date") == expected);
			}

			SECTION("The file date depends on the settings")
			{
				settings->setValue("Save/MetadataDatabase", true);
				img = ImageFactory::build(site, details, profile);

				// Defaults to the old "keep date" setting
				REQUIRE(img->fileDate(profile) == sourceDate);
				settings->setValue("Save/keepDate", false);
				REQUIRE(!img->fileDate(profile).isValid());

				settings->setValue("Save/fileDate", "original");
				REQUIRE(img->fileDate(profile) == olderDate);
				settings->setValue("Save/fileDate", "source");
				REQUIRE(img->fileDate(profile) == sourceDate);
				settings->setValue("Save/fileDate", "download");
				REQUIRE(!img->fileDate(profile).isValid());
			}

			SECTION("The original date falls back to the download date if no source has a date")
			{
				const bool hasDate = GENERATE(false, true);
				CAPTURE(hasDate);
				settings->setValue("Save/MetadataDatabase", false); // Only use the current post
				if (!hasDate) {
					details.remove("created_at");
				}
				img = ImageFactory::build(site, details, profile);

				const QString year = hasDate ? QString("2016") : QDateTime::currentDateTimeUtc().toString("yyyy");
				REQUIRE(Filename("javascript:String(merged_date.getUTCFullYear())").path(*img, profile, "", 0, Filename::Complex) == QStringList(year));
				REQUIRE(Filename("%merged_date:format=yyyy%").path(*img, profile, "", 0, Filename::Complex) == QStringList(year));
				REQUIRE(img->token<QVariant>("merged_date").isValid() == hasDate); // The token itself is still the actual date
			}

			SECTION("Posts without a date use the original date")
			{
				settings->setValue("Save/MetadataDatabase", true);
				settings->setValue("Save/fileDate", "source");
				details.remove("created_at");
				img = ImageFactory::build(site, details, profile);

				REQUIRE(!img->createdAt().isValid());
				REQUIRE(img->fileDate(profile) == olderDate); // The source date falls back to the original date
				settings->setValue("Save/fileDate", "original");
				REQUIRE(img->fileDate(profile) == olderDate);
				settings->setValue("Save/fileDate", "download");
				REQUIRE(!img->fileDate(profile).isValid());

				// Without any known date, it falls back to the download date
				settings->setValue("Save/fileDate", "source");
				settings->setValue("Save/MetadataDatabase", false);
				REQUIRE(!img->fileDate(profile).isValid());
			}
		}

		SECTION("Merged tokens use the same tag settings as their base token")
		{
			settings->setValue("Save/MetadataDatabase", true);

			MetadataDatabaseEntry gelbooru;
			gelbooru.md5 = "1bc29b36f623ba82aaf6724fd3b16718";
			gelbooru.website = "gelbooru.com";
			gelbooru.id = "5680029";
			gelbooru.tags.insert("artist", { "artist2", "artist1" });
			gelbooru.tags.insert("copyright", { "fate/stay_night" });
			gelbooru.tags.insert("general", { "tag4" });
			gelbooru.allTags = QStringList { "artist2", "artist1", "fate/stay_night", "tag4" };
			REQUIRE(profile->metadataDatabase()->save(gelbooru));
			details["tags_copyright"] = "fate ";

			SECTION("Ignored tags are moved to general")
			{
				profile->addIgnored("artist1");
				img = ImageFactory::build(site, details, profile);

				REQUIRE(img->token<QStringList>("artist").isEmpty());
				REQUIRE(img->token<QStringList>("merged_artist") == QStringList("artist2"));
				REQUIRE(img->token<QStringList>("general").contains("artist1"));
				REQUIRE(img->token<QStringList>("merged_general").contains("artist1"));
				REQUIRE(img->token<QStringList>("merged_general").count("artist1") == 1);
			}

			SECTION("Shorter copyrights")
			{
				const bool useShorter = GENERATE(false, true);
				CAPTURE(useShorter);
				settings->setValue("Save/copyright_useshorter", useShorter);
				img = ImageFactory::build(site, details, profile);

				const QStringList expected = useShorter ? QStringList("fate") : QStringList({ "fate/stay_night", "fate" });
				REQUIRE(img->token<QStringList>("merged_copyright") == expected);
			}

			SECTION("Removed tags")
			{
				profile->setRemovedTags("tag4 artist*");
				img = ImageFactory::build(site, details, profile);

				REQUIRE(!img->token<QStringList>("merged_general").contains("tag4"));
				REQUIRE(img->token<QStringList>("merged_general").contains("tag1"));
				REQUIRE(img->token<QStringList>("merged_artist").isEmpty());
				REQUIRE(!img->token<QStringList>("merged_all").contains("tag4"));
			}
		}
	}

	SECTION("Unparseable dates are considered missing")
	{
		details["created_at"] = "not a date";
		img = ImageFactory::build(site, details, profile);

		REQUIRE(!img->createdAt().isValid());
		REQUIRE(!img->tokens(profile).contains("date"));
		REQUIRE(img->token<QString>("date_raw") == QString("not a date"));
	}

	SECTION("Serialization")
	{
		QJsonObject json;
		img->write(json);

		Image dest(profile);
		dest.read(json, profile->getSites());

		REQUIRE(dest.id() == img->id());
		REQUIRE(dest.md5() == img->md5());
		REQUIRE(dest.fileSize() == img->fileSize());

		REQUIRE(dest.url() == img->url());
		REQUIRE(dest.url(Image::Size::Sample) == img->url(Image::Size::Sample));
		REQUIRE(dest.url(Image::Size::Thumbnail) == img->url(Image::Size::Thumbnail));
	}

	SECTION("Serialization of gallery information")
	{
		details["position"] = "7";
		details["gallery_count"] = "42";
		img = ImageFactory::build(site, details, profile);

		QJsonObject json;
		img->write(json);

		Image dest(profile);
		REQUIRE(dest.read(json, profile->getSites()));

		REQUIRE(dest.galleryCount() == 42);
		REQUIRE(dest.tokens(profile)["position"].value().toInt() == 7);
	}

	SECTION("Default tokens")
	{
		details.remove("rating");

		img = ImageFactory::build(site, details, profile);
		const auto tokens = img->tokens(profile);

		REQUIRE(tokens.contains("rating"));
		REQUIRE(tokens["rating"].value().toString() == "unknown");
	}
}
