#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QScopedPointer>
#include <QSettings>
#include <QStringList>
#include "filename/filename.h"
#include "loader/token.h"
#include "models/image.h"
#include "models/image-factory.h"
#include "models/profile.h"
#include "models/site.h"
#include "models/source.h"
#include "catch.h"
#include "source-helpers.h"


void assertPath(Profile *profile, QSharedPointer<Image> img, const QString &format, const QStringList &expected, QString path = "", bool shouldFixFilename = true, bool fullPath = false, bool keepInvalidTokens = false, bool useTokens = true)
{
	if (path.isEmpty()) {
		path = QDir::homePath();
	}

	// Convert directory separators
	QStringList expectedNative;
	if (shouldFixFilename) {
		expectedNative.reserve(expected.count());
		for (const QString &exp : expected) {
			expectedNative.append(QDir::toNativeSeparators(exp));
		}
	} else {
		expectedNative = expected;
	}

	Filename::PathFlags flags = Filename::Complex | Filename::CapLength;
	if (shouldFixFilename) {
		flags |= Filename::Fix;
	}
	if (fullPath) {
		flags |= Filename::IncludeFolder;
	}
	if (keepInvalidTokens) {
		flags |= Filename::KeepInvalidTokens;
	}

	QMap<QString, Token> tokens;
	if (useTokens) {
		tokens = img->tokens(profile);
	} else {
		tokens.insert("allos", img->tokens(profile).value("allos"));
	}

	Filename fn(format);
	QStringList actual = fn.path(useTokens ? img->tokens(profile) : QMap<QString, Token>(), profile, path, 7, flags);
	REQUIRE(actual == expectedNative);
}

void assertPath(Profile *profile, QSharedPointer<Image> img, const QString &format, const QString &expected, const QString &path = "", bool shouldFixFilename = true, bool fullPath = false, bool keepInvalidTokens = false)
{
	assertPath(profile, img, format, QStringList() << expected, path, shouldFixFilename, fullPath, keepInvalidTokens);
}


TEST_CASE("Filename")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");

	// Make tmp dir if not already existing
	QDir tmp("tests/resources/");
	if (!tmp.exists("tmp")) {
		tmp.mkdir("tmp");
	}

	QMap<QString, QString> details;
	details["md5"] = "1bc29b36f623ba82aaf6724fd3b16718";
	details["ext"] = "jpg";
	details["author"] = "superauthor";
	details["status"] = "tested";
	details["filename"] = "oldfilename";
	details["search"] = "testing well";
	details["id"] = "7331";
	details["score"] = "21";
	details["parent_id"] = "1337";
	details["file_size"] = "1234567";
	details["creator_id"] = "1234";
	details["has_children"] = "true";
	details["has_note"] = "true";
	details["has_comments"] = "true";
	details["file_url"] = "https://test.com/img/oldfilename.jpg";
	details["sample_url"] = "https://test.com/sample/oldfilename.jpg";
	details["preview_url"] = "https://test.com/preview/oldfilename.jpg";
	details["width"] = "800";
	details["height"] = "600";
	details["source"] = "https://google.com/";
	details["tags_general"] = "tag1 tag2 tag3 test_tag1 test_tag2 test_tag3";
	details["tags_artist"] = "artist1";
	details["tags_copyright"] = "copyright1 copyright2";
	details["tags_character"] = "character1 character2";
	details["tags_species"] = "";
	details["tags_meta"] = "";
	details["created_at"] = "1471513944";
	details["rating"] = "safe";
	details["name"] = "Test gallery name";

	const QScopedPointer<Profile> pProfile(makeProfile());
	auto *profile = pProfile.data();

	auto *settings = profile->getSettings();
	profile->setRemovedTags("");
	settings->setValue("Save/separator", " ");
	settings->setValue("Save/character_value", "group");
	settings->setValue("Save/character_multiple", "replaceAll");
	settings->setValue("Save/copyright_value", "crossover");
	settings->setValue("Save/copyright_multiple", "replaceAll");
	settings->setValue("Save/character_empty", "unknown");
	settings->setValue("Save/replaceblanks", true);

	Site *site = profile->getSites().value("danbooru.donmai.us");
	REQUIRE(site != nullptr);

	auto gallery = ImageFactory::build(site, details, profile);
	details.remove("name");
	auto img = ImageFactory::build(site, details, profile);
	img->setParentGallery(gallery);

	SECTION("DefaultConstructor")
	{
		Filename fn;

		REQUIRE(fn.format().isEmpty() == true);
	}

	SECTION("GetFormat")
	{
		QString format = "%md5%.%ext%";
		Filename fn(format);

		REQUIRE(fn.format() == format);
	}

	SECTION("SetFormat")
	{
		QString format = "%md5%.%ext%";
		Filename fn("%id%.%ext%");
		fn.setFormat(format);

		REQUIRE(fn.format() == format);
	}

	SECTION("PathSimple")
	{
		assertPath(profile, img, "%md5%.%ext%", "1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("PathComplex")
	{
		assertPath(profile, img,
			"%artist%/%copyright%/%character%/%md5%.%ext%",
			"artist1/crossover/group/1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("PathKeepAll")
	{
		settings->setValue("Save/character_multiple", "keepAll");

		assertPath(profile, img,
			"%artist%/%copyright%/%character%/%md5%.%ext%",
			"artist1/crossover/character1 character2/1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("PathKeepN")
	{
		settings->setValue("Save/character_multiple", "keepN");
		settings->setValue("Save/character_multiple_keepN", 1);

		assertPath(profile, img,
			"%artist%/%copyright%/%character%/%md5%.%ext%",
			"artist1/crossover/character1/1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("PathSort")
	{
		details["tags_copyright"] = "copyright2 copyright1";
		settings->setValue("Save/copyright_multiple", "keepAll");
		settings->setValue("Save/copyright_sort", "name");
		img = ImageFactory::build(site, details, profile);

		assertPath(profile, img, "%copyright%", "copyright1 copyright2");
	}
	SECTION("PathKeepNThenAdd")
	{
		settings->setValue("Save/character_multiple", "keepNThenAdd");
		settings->setValue("Save/character_multiple_keepNThenAdd_keep", 1);
		settings->setValue("Save/character_multiple_keepNThenAdd_add", " (and %count% of %total%)");
		assertPath(profile, img,
			"%artist%/%copyright%/%character%/%md5%.%ext%",
			"artist1/crossover/character1 (and 1 of 2)/1bc29b36f623ba82aaf6724fd3b16718.jpg");

		settings->setValue("Save/character_multiple_keepNThenAdd_keep", 2);
		assertPath(profile, img,
			"%artist%/%copyright%/%character%/%md5%.%ext%",
			"artist1/crossover/character1 character2/1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("PathIgnoredTags")
	{
		profile->setRemovedTags("character1");
		img = ImageFactory::build(site, details, profile);
		assertPath(profile, img,
			"%artist%/%copyright%/%character%/%md5%.%ext%",
			"artist1/crossover/character2/1bc29b36f623ba82aaf6724fd3b16718.jpg");

		profile->setRemovedTags("character*");
		img = ImageFactory::build(site, details, profile);
		assertPath(profile, img,
			"%artist%/%copyright%/%character%/%md5%.%ext%",
			"artist1/crossover/unknown/1bc29b36f623ba82aaf6724fd3b16718.jpg");

		settings->setValue("Save/character_empty", "");
		img = ImageFactory::build(site, details, profile);
		assertPath(profile, img,
			"%artist%/%copyright%/%character%/%md5%.%ext%",
			"artist1/crossover/1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("Date fallbacks")
	{
		const QDateTime postDate(QDate(2020, 1, 2), QTime(3, 4, 5), Qt::UTC);
		const QDateTime downloadDate(QDate(2024, 6, 7), QTime(8, 9, 10), Qt::UTC);

		// Valid dates are kept, missing ones use the download date
		QMap<QString, Token> tokens {
			{ "date", Token(QVariant(postDate)) },
			{ "merged_date", Token([]() { return QVariant(); }) },
		};
		// Conditions use the source data even when the output falls back to the file date.
		REQUIRE(Filename("<%date%?dated:undated>-<%merged_date%?known:missing>-%merged_date:format=yyyy%").path(tokens, profile, "", 0, Filename::Complex, downloadDate) == QStringList("dated-missing-2024"));
		Filename::addDateFallbacks(tokens, downloadDate);
		REQUIRE(tokens["date"].value().toDateTime() == postDate);
		REQUIRE(tokens["merged_date"].value().toDateTime() == downloadDate);

		// Missing tokens are added
		QMap<QString, Token> empty;
		Filename::addDateFallbacks(empty, downloadDate);
		REQUIRE(empty["date"].value().toDateTime() == downloadDate);
		REQUIRE(empty["merged_date"].value().toDateTime() == downloadDate);
	}
	SECTION("Posts without a date use the download date")
	{
		details.remove("created_at");
		auto noDate = ImageFactory::build(site, details, profile);
		REQUIRE(!noDate->createdAt().isValid());

		const QString year = QDateTime::currentDateTime().toString("yyyy");
		REQUIRE(Filename("%date:format=yyyy%").path(*noDate, profile, "", 7, Filename::Complex) == QStringList(year));
		REQUIRE(Filename("<%date%?dated:undated>-<%merged_date%?known:missing>").path(*noDate, profile, "", 7, Filename::Complex) == QStringList("undated-missing"));
		REQUIRE(Filename("javascript:String(date.getFullYear())").path(*noDate, profile, "", 7, Filename::Complex) == QStringList(year));
		REQUIRE(Filename("javascript:String(merged_date.getFullYear())").path(*noDate, profile, "", 7, Filename::Complex) == QStringList(year));
	}
	SECTION("Merged tokens use the settings of their base token")
	{
		settings->setValue("Save/general_sep", "+");
		const auto path = [&](const QString &format) {
			return Filename(format).path(*img, profile, "", 7, Filename::Complex);
		};

		for (const QString &type : { "general", "artist", "copyright", "character", "model", "species", "meta", "contributor", "photo_set", "lore" }) {
			CAPTURE(type);
			REQUIRE(path("%merged_" + type + "%") == path("%" + type + "%"));
		}
		REQUIRE(path("%merged_general%").first().contains("+"));
		REQUIRE(path("%merged_character%") == QStringList("group"));
		REQUIRE(path("%merged_species%") == QStringList("unknown"));
	}
	SECTION("PathEmptyDirs")
	{
		assertPath(profile, img,
			"%artist%/%test%/%md5%.%ext%",
			"artist1/1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("PathEmptyDirsNetworkDrive")
	{
		assertPath(profile, img,
			"%md5%.%ext%",
			"//NetworkDrive/Grabber/1bc29b36f623ba82aaf6724fd3b16718.jpg",
			"//NetworkDrive/Grabber", true, true);
	}
	SECTION("PathKeptTokens")
	{
		assertPath(profile, img,
			"%artist%/%path%/%md5%.%ext%",
			"artist1/%path%/1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("PathFull")
	{
		assertPath(profile, img,
			"%md5%.%ext%",
			"tests/directory/1bc29b36f623ba82aaf6724fd3b16718.jpg",
			"tests/directory/",
			true, true);
		assertPath(profile, img,
			"%md5%.%ext%",
			"tests/directory/1bc29b36f623ba82aaf6724fd3b16718.jpg",
			"tests/directory",
			true, true);
		assertPath(profile, img,
			"/%md5%.%ext%",
			"tests/directory/1bc29b36f623ba82aaf6724fd3b16718.jpg",
			"tests/directory/",
			true, true);
		assertPath(profile, img,
			"/%md5%.%ext%",
			"tests/directory/1bc29b36f623ba82aaf6724fd3b16718.jpg",
			"tests/directory",
			true, true);
	}

	SECTION("PathSimpleJavascript")
	{
		assertPath(profile, img, "javascript:md5 + '.' + ext", "1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}

	SECTION("PathJavascriptToken")
	{
		settings->setValue("Save/copyright_multiple", "keepAll");
		assertPath(profile, img, "javascript:copyright", "copyright1 copyright2");
	}

	SECTION("PathJavascriptArray")
	{
		// TODO(Bionus): make the "keepAll" unnecessary for this array
		settings->setValue("Save/copyright_multiple", "keepAll");
		assertPath(profile, img, "javascript:copyrights.join('-')", "copyright1-copyright2");
	}

	SECTION("PathJavascriptDate")
	{
		assertPath(profile, img, "javascript:date.toISOString().slice(0, 10)", "2016-08-18");
	}

	SECTION("PathInvalidJavascript")
	{
		assertPath(profile, img, "javascript:'", QStringList());
	}

	SECTION("ExpandTagSimple")
	{
		assertPath(profile, img,
			"<image contains the tag \"tag1\"><\"unknown\" is one of the image tags> %md5%.%ext%",
			"image contains the tag tag1 1bc29b36f623ba82aaf6724fd3b16718.jpg");
		assertPath(profile, img,
			"<image contains the tag \"unknown\"><\"tag2\" is one of the image tags> %md5%.%ext%",
			"tag2 is one of the image tags 1bc29b36f623ba82aaf6724fd3b16718.jpg");
		assertPath(profile, img,
			"<image contains the tag \"tag1\"><\"tag2\" is one of the image tags> %md5%.%ext%",
			"image contains the tag tag1tag2 is one of the image tags 1bc29b36f623ba82aaf6724fd3b16718.jpg");
		assertPath(profile, img,
			"<image contains the tag \"unknown1\"><\"unknown2\" is one of the image tags> %md5%.%ext%",
			"1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("ExpandTagEmpty")
	{
		assertPath(profile, img,
			"<\"tag1\"><\"\"> %md5%.%ext%",
			"tag1 1bc29b36f623ba82aaf6724fd3b16718.jpg");
		assertPath(profile, img,
			"<\"unknown\"><\"\"> %md5%.%ext%",
			"1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("ExpandTagWithInvalidCharacter")
	{
		assertPath(profile, img, "<\"fate/stay_night\"/>%md5%.%ext%", "1bc29b36f623ba82aaf6724fd3b16718.jpg");

		details["tags_copyright"] = "fate/stay_night";
		img = ImageFactory::build(site, details, profile);

		assertPath(profile, img, "<\"fate/stay_night\"/>%md5%.%ext%", "fate_stay_night/1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("ExpandTagInvert")
	{
		assertPath(profile, img,
			"<image does not contain the tag !\"tag1\"><!\"unknown\" is not one of the image tags> %md5%.%ext%",
			"unknown is not one of the image tags 1bc29b36f623ba82aaf6724fd3b16718.jpg");
		assertPath(profile, img,
			"<image does not contain the tag !\"unknown\"><!\"tag2\" is not one of the image tags> %md5%.%ext%",
			"image does not contain the tag unknown 1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("ExpandTagMultiple")
	{
		assertPath(profile, img, "<\"tag1\" \"tag2\"/>%md5%.%ext%", "tag1 tag2/1bc29b36f623ba82aaf6724fd3b16718.jpg");
		assertPath(profile, img, "<\"tag1\" \"tag4\"/>%md5%.%ext%", "1bc29b36f623ba82aaf6724fd3b16718.jpg");

		assertPath(profile, img, "<\"tag1\" !\"tag4\"/>%md5%.%ext%", "tag1 tag4/1bc29b36f623ba82aaf6724fd3b16718.jpg");
		assertPath(profile, img, "<\"tag1\" !\"tag2\"/>%md5%.%ext%", "1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("ExpandTagIgnore")
	{
		assertPath(profile, img, "<\"tag1\"folder1/>%md5%.%ext%", "tag1folder1/1bc29b36f623ba82aaf6724fd3b16718.jpg", "", false);
		assertPath(profile, img, "<-\"tag1\"folder1/>%md5%.%ext%", "folder1/1bc29b36f623ba82aaf6724fd3b16718.jpg", "", false);

		assertPath(profile, img, "<\"tag1\"\"tag2\"folder1/>%md5%.%ext%", "tag1tag2folder1/1bc29b36f623ba82aaf6724fd3b16718.jpg", "", false);
		assertPath(profile, img, "<-\"tag1\"-\"tag2\"folder1/>%md5%.%ext%", "folder1/1bc29b36f623ba82aaf6724fd3b16718.jpg", "", false);

		assertPath(profile, img, "<\"tag1\" \"tag2\"/>%md5%.%ext%", "tag1 tag2/1bc29b36f623ba82aaf6724fd3b16718.jpg", "", false);
		assertPath(profile, img, "<\"tag1\"-\"tag2\"/>%md5%.%ext%", "tag1/1bc29b36f623ba82aaf6724fd3b16718.jpg", "", false);
		assertPath(profile, img, "<-\"tag1\"\"tag2\"/>%md5%.%ext%", "tag2/1bc29b36f623ba82aaf6724fd3b16718.jpg", "", false);
		assertPath(profile, img, "<-\"tag1\"-\"tag2\"/>%md5%.%ext%", "/1bc29b36f623ba82aaf6724fd3b16718.jpg", "", false);
	}
	SECTION("ExpandTokenSimple")
	{
		assertPath(profile, img,
			"image - <%artist% some text><text %nothing%> %md5%.%ext%",
			"image - artist1 some text 1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("Expand token with options")
	{
		assertPath(profile, img,
			"image - <%artist:maxlength=4% some text><text %nothing:maxlength=4%> %md5%.%ext%",
			"image - arti some text 1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("ExpandTokenInvert")
	{
		assertPath(profile, img,
			"image - <!%artist% some text><text !%nothing%> %md5%.%ext%",
			"image - text  1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("ExpandTokenComplex")
	{
		/*assertPath(profile, img, "image - <%artist% some text <%nothing% another text> test><<%character% some text> text %nothing%> %md5%.%ext%",
					"image - artist1 some text  test 1bc29b36f623ba82aaf6724fd3b16718.jpg");
		assertPath(profile, img, "image - <%model% some text <%nothing% another text> test><<%character% some text> text %nothing%> %md5%.%ext%",
					"image -  1bc29b36f623ba82aaf6724fd3b16718.jpg");*/
	}
	SECTION("ExpandMultipleMixed")
	{
		assertPath(profile, img, "<\"tag1\" %artist%/>%md5%.%ext%", "tag1 artist1/1bc29b36f623ba82aaf6724fd3b16718.jpg");
		assertPath(profile, img, "<\"tag1\" %nothing%/>%md5%.%ext%", "1bc29b36f623ba82aaf6724fd3b16718.jpg");

		assertPath(profile, img, "<\"tag1\"!%nothing%/>%md5%.%ext%", "tag1/1bc29b36f623ba82aaf6724fd3b16718.jpg");
		assertPath(profile, img, "<\"tag1\"!%artist%/>%md5%.%ext%", "1bc29b36f623ba82aaf6724fd3b16718.jpg");

		assertPath(profile, img, "<\"tag1\"-%artist%/>%md5%.%ext%", "tag1/1bc29b36f623ba82aaf6724fd3b16718.jpg");
		assertPath(profile, img, "<-\"tag1\"%artist%/>%md5%.%ext%", "artist1/1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("ExpandEscaping")
	{
		assertPath(profile, img, "<<Value>>%md5%<</Value>>", "<Value>1bc29b36f623ba82aaf6724fd3b16718</Value>", "", false);
	}

	SECTION("Conditions")
	{
		SECTION("Basic")
		{
			assertPath(profile, img, "<\"tag1\"?yes/>%md5%.%ext%", "yes/1bc29b36f623ba82aaf6724fd3b16718.jpg");
			assertPath(profile, img, "<\"tag1\"?yes:no>/%md5%.%ext%", "yes/1bc29b36f623ba82aaf6724fd3b16718.jpg");
		}

		SECTION("Invertion")
		{
			assertPath(profile, img, "<!\"tag1\"?yes/>%md5%.%ext%", "1bc29b36f623ba82aaf6724fd3b16718.jpg");
			assertPath(profile, img, "<!\"tag1\"?yes:no>/%md5%.%ext%", "no/1bc29b36f623ba82aaf6724fd3b16718.jpg");
		}

		SECTION("'And' operator")
		{
			assertPath(profile, img, "<\"tag1\" & \"not_found\"?yes/>%md5%.%ext%", "1bc29b36f623ba82aaf6724fd3b16718.jpg");
			assertPath(profile, img, "<\"tag1\" & \"tag2\"?yes/>%md5%.%ext%", "yes/1bc29b36f623ba82aaf6724fd3b16718.jpg");
		}

		SECTION("'Or' operator")
		{
			assertPath(profile, img, "<\"tag1\" | \"not_found\"?yes/>%md5%.%ext%", "yes/1bc29b36f623ba82aaf6724fd3b16718.jpg");
			assertPath(profile, img, "<\"not_found\" | \"not_found_2\"?yes/>%md5%.%ext%", "1bc29b36f623ba82aaf6724fd3b16718.jpg");
		}

		SECTION("Multiple expressions")
		{
			assertPath(profile, img, "<\"tag1\"?%id% and %rating%/>%md5%.%ext%", "7331 and safe/1bc29b36f623ba82aaf6724fd3b16718.jpg");
		}
	}

	SECTION("Forced MD5 calculation")
	{
		img->setSavePath("");
		assertPath(profile, img, "%md5_forced%", QStringList());

		img->setSavePath("tests/resources/image_1x1.png");
		assertPath(profile, img, "%md5_forced%", "956ddde86fb5ce85218b21e2f49e5c50");
	}

	SECTION("Options")
	{
		SECTION("Max length")
		{
			assertPath(profile, img, "%md5:maxlength=8%.%ext%", "1bc29b36.jpg");
		}

		SECTION("Multiple options")
		{
			assertPath(profile, img, "%md5:maxlength=16,maxlength=8%.%ext%", "1bc29b36.jpg");
		}

		SECTION("htmlescape")
		{
			assertPath(profile, img, "%search:htmlescape%.%ext%", "testing well.jpg");
		}
	}
	SECTION("PathOptionDateFormat")
	{
		assertPath(profile, img, "%date:format=yyyy-MM-dd%.%ext%", "2016-08-18.jpg");
	}
	SECTION("PathOptionDateTimezone")
	{
		assertPath(profile, img, "%date:format=yyyy-MM-dd HH-mm%.%ext%", "2016-08-18 09-52.jpg");
		assertPath(profile, img, "%date:format=yyyy-MM-dd HH-mm,timezone=UTC%.%ext%", "2016-08-18 09-52.jpg");
		assertPath(profile, img, "%date:format=yyyy-MM-dd HH-mm,timezone=UTC+01:00%.%ext%", "2016-08-18 10-52.jpg");
		assertPath(profile, img, "%date:format=yyyy-MM-dd HH-mm,timezone=error_not_found%.%ext%", "2016-08-18 09-52.jpg");
	}
	SECTION("PathOptionTagNamespace")
	{
		settings->setValue("Save/character_multiple", "keepAll");

		assertPath(profile, img, "%character:includenamespace,unsafe%", "character:character1 character:character2", "", false);
	}
	SECTION("PathOptionTagNamespaceSeparator")
	{
		settings->setValue("Save/separator", "c");
		settings->setValue("Save/character_multiple", "keepAll");

		assertPath(profile, img, "%character:includenamespace,unsafe%", "character:character1ccharacter:character2", "", false);
	}
	SECTION("PathOptionTagNamespaceComplex")
	{
		settings->setValue("Save/artist_multiple", "keepAll");
		settings->setValue("Save/copyright_multiple", "keepAll");
		settings->setValue("Save/character_multiple", "keepAll");
		settings->setValue("Save/replaceblanks", true);

		assertPath(profile, img,
			"%all:ignorenamespace=general,includenamespace,unsafe,separator=\n%\n\n%general%",
			"artist:artist1\ncharacter:character1\ncharacter:character2\ncopyright:copyright1\ncopyright:copyright2\n\ntag1 tag2 tag3 test_tag1 test_tag2 test_tag3",
			"", false);
	}
	SECTION("PathOptionTagExcludeNamespace")
	{
		settings->setValue("Save/artist_multiple", "keepAll");
		settings->setValue("Save/copyright_multiple", "keepAll");
		settings->setValue("Save/character_multiple", "keepAll");
		settings->setValue("Save/replaceblanks", true);

		assertPath(profile, img,
			"%all:includenamespace,excludenamespace=general character,unsafe%",
			"tag1 tag2 tag3 test_tag1 test_tag2 test_tag3 artist:artist1 character1 character2 copyright:copyright1 copyright:copyright2", "", false);
	}
	SECTION("PathOptionTagSeparator")
	{
		assertPath(profile, img, "%general:separator=+%", "tag1+tag2+tag3+test_tag1+test_tag2+test_tag3");
	}
	SECTION("PathOptionTagSeparatorEscape")
	{
		assertPath(profile, img, "%general:separator=^,%", "tag1,tag2,tag3,test_tag1,test_tag2,test_tag3");
	}
	SECTION("PathOptionCase")
	{
		assertPath(profile, img, "%general:case,separator=+%", "tag1+tag2+tag3+test_tag1+test_tag2+test_tag3");
		assertPath(profile, img, "%general:case=invalid,separator=+%", "tag1+tag2+tag3+test_tag1+test_tag2+test_tag3");
		assertPath(profile, img, "%general:case=lower,separator=+%", "tag1+tag2+tag3+test_tag1+test_tag2+test_tag3");
		assertPath(profile, img, "%general:case=upper_first,separator=+%", "Tag1+Tag2+Tag3+Test_tag1+Test_tag2+Test_tag3");
		assertPath(profile, img, "%general:case=upper,separator=+%", "Tag1+Tag2+Tag3+Test_Tag1+Test_Tag2+Test_Tag3");
		assertPath(profile, img, "%general:case=caps,separator=+%", "TAG1+TAG2+TAG3+TEST_TAG1+TEST_TAG2+TEST_TAG3");
	}
	SECTION("PathOptionCount")
	{
		assertPath(profile, img, "%md5% (%count%).%ext%", "1bc29b36f623ba82aaf6724fd3b16718 (7).jpg");
		assertPath(profile, img, "%md5% (%count:length=3%).%ext%", "1bc29b36f623ba82aaf6724fd3b16718 (007).jpg");
	}
	SECTION("PathOptionNumSingle")
	{
		QFile::remove("tests/resources/tmp/7331 (1).jpg");

		assertPath(profile, img,
			"%id% (%num%).%ext%",
			"7331 (1).jpg",
			"tests/resources/tmp/");
	}
	SECTION("PathOptionNumSingleLength")
	{
		QFile::remove("tests/resources/tmp/7331 (001).jpg");

		assertPath(profile, img,
			"%id% (%num:length=3%).%ext%",
			"7331 (001).jpg",
			"tests/resources/tmp/");
	}
	SECTION("PathOptionNumMultiple")
	{
		QFile("tests/resources/image_1x1.png").copy("tests/resources/tmp/7331 (1).jpg");
		QFile("tests/resources/image_1x1.png").copy("tests/resources/tmp/7331 (2).jpg");

		assertPath(profile, img,
			"%id% (%num%).%ext%",
			"7331 (3).jpg",
			"tests/resources/tmp/");

		QFile::remove("tests/resources/tmp/7331 (1).jpg");
		QFile::remove("tests/resources/tmp/7331 (2).jpg");
	}
	SECTION("PathOptionNumNoExt")
	{
		QFile("tests/resources/image_1x1.png").copy("tests/resources/tmp/7331 (1).jpg");
		QFile("tests/resources/image_1x1.png").copy("tests/resources/tmp/7331 (2).png");
		QFile("tests/resources/image_1x1.png").copy("tests/resources/tmp/7331 (3).png");

		assertPath(profile, img,
			"%id% (%num%).%ext%",
			"7331 (2).jpg",
			"tests/resources/tmp/");

		assertPath(profile, img,
			"%id% (%num:noext%).%ext%",
			"7331 (4).jpg",
			"tests/resources/tmp/");

		QFile::remove("tests/resources/tmp/7331 (1).png");
		QFile::remove("tests/resources/tmp/7331 (2).png");
	}
	SECTION("PathOptionNumAboveTen")
	{
		#if false
			int count = 15;
			for (int i = 1; i < count; ++i) {
				QFile("tests/resources/image_1x1.png").copy("tests/resources/tmp/7331 (" + QString::number(i) + ").jpg");
			}

			assertPath(profile, img,
			"%id% (%num%).%ext%",
			"7331 (" + QString::number(count) + ").jpg",
			"tests/resources/tmp/");

			for (int i = 1; i < count; ++i) {
				QFile::remove("tests/resources/tmp/7331 (" + QString::number(i) + ").jpg");
			}
		#endif
	}

	SECTION("PathOptionSort")
	{
		details["tags_copyright"] = "copyright2 copyright1";
		settings->setValue("Save/copyright_multiple", "keepAll");
		img = ImageFactory::build(site, details, profile);

		assertPath(profile, img, "%copyright%", "copyright2 copyright1");
		assertPath(profile, img, "%copyright:sort%", "copyright1 copyright2");
	}

	SECTION("PathSpecies")
	{
		details["tags_species"] = "test_species";
		img = ImageFactory::build(site, details, profile);

		assertPath(profile, img, "%species%.%ext%", "test_species.jpg");
	}

	SECTION("PathMeta")
	{
		details["tags_meta"] = "test_meta";
		img = ImageFactory::build(site, details, profile);

		assertPath(profile, img, "%meta%.%ext%", "test_meta.jpg");
	}

	SECTION("PathNoJpeg")
	{
		details["ext"] = "jpeg";
		settings->setValue("Save/noJpeg", true);
		img = ImageFactory::build(site, details, profile);
		assertPath(profile, img, "%ext%", "jpg");

		details["ext"] = "jpeg";
		settings->setValue("Save/noJpeg", false);
		img = ImageFactory::build(site, details, profile);
		assertPath(profile, img, "%ext%", "jpeg");
	}

	SECTION("PathKeepInvalidTokens")
	{
		assertPath(profile, img, "%invalid_token% %ext%", "%invalid_token% jpg", "", true, false, true);
		assertPath(profile, img, "%ext% %invalid_token%", "jpg %invalid_token%", "", true, false, true);
	}

	SECTION("PathForbiddenSeparator")
	{
		settings->setValue("Save/copyright_multiple", "keepAll");
		assertPath(profile, img, "%copyright:separator=/%", "copyright1/copyright2");
	}

	SECTION("PathGalleryName")
	{
		assertPath(profile, img, "%gallery.name%/%name%-%md5%.%ext%", "Test gallery name/-1bc29b36f623ba82aaf6724fd3b16718.jpg");
		assertPath(profile, img, "javascript:gallery.name + '/' + name + '-' + md5 + '.' + ext", "Test gallery name/-1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}

	SECTION("PathGalleryCountAndPosition")
	{
		QMap<QString, QString> galleryDetails = details;
		galleryDetails["type"] = "gallery";
		galleryDetails["gallery_count"] = "12";
		auto countedGallery = ImageFactory::build(site, galleryDetails, profile);

		QMap<QString, QString> imageDetails = details;
		imageDetails["position"] = "3";
		auto galleryImg = ImageFactory::build(site, imageDetails, profile);
		galleryImg->setParentGallery(countedGallery);

		assertPath(profile, galleryImg, "%gallery.position%-%gallery.count%.%ext%", "3-12.jpg");
		assertPath(profile, galleryImg, "%gallery.position:length=3%.%ext%", "003.jpg");
		assertPath(profile, galleryImg, "javascript:gallery.position + '-' + gallery.count + '.' + ext", "3-12.jpg");
	}

	SECTION("PathGalleryCountUnknown")
	{
		// No "gallery_count" in the gallery details, and no position for the image
		assertPath(profile, img, "<%gallery.count%-><%gallery.position%->%md5%.%ext%", "1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}

	SECTION("PathSingleImageGallery")
	{
		// Images marked as a gallery of one image by their source (ex: Pixiv) are their own gallery
		QMap<QString, QString> singleDetails = details;
		singleDetails["gallery_count"] = "1";
		singleDetails["position"] = "4";
		auto single = ImageFactory::build(site, singleDetails, profile);

		assertPath(profile, single, "%gallery.id%_p%gallery.position%-%gallery.count%-%position%.%ext%", "7331_p1-1-4.jpg");
		assertPath(profile, single, "javascript:gallery.id + '_p' + gallery.position + '-' + gallery.count + '.' + ext", "7331_p1-1.jpg");
		REQUIRE(single->counter().isEmpty());

		// JavaScript filenames evaluate every token, including the "grabber" one that uses the default filename
		settings->setValue("Save/filename", "javascript:gallery.id + '.' + ext");
		auto singleJs = ImageFactory::build(site, singleDetails, profile);
		assertPath(profile, singleJs, "javascript:gallery.id + '_p' + gallery.position + '.' + ext", "7331_p1.jpg");
		settings->remove("Save/filename");

		// Other standalone images are not part of any gallery
		QMap<QString, QString> standaloneDetails = details;
		standaloneDetails.remove("name");
		auto standalone = ImageFactory::build(site, standaloneDetails, profile);
		assertPath(profile, standalone, "<%gallery.id%_p%gallery.position%_>%md5%.%ext%", "1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}

	SECTION("ExpandTokensSimple")
	{
		QString format = "%artist%/%copyright%/%character%/%md5%.%ext%";

		Filename fn(format);
		settings->setValue("Save/character_multiple", "replaceAll");
		QList<QMap<QString, Token>> replaces = fn.expandTokens(img->tokens(profile), settings);

		REQUIRE(replaces.count() == 1);
		REQUIRE(replaces[0]["artist"].toString() == QString("artist1"));
		REQUIRE(replaces[0]["copyright"].toString() == QString("crossover"));
		REQUIRE(replaces[0]["character"].toString() == QString("group"));
	}
	SECTION("ExpandTokensMultiple")
	{
		QString format = "%artist%/%copyright%/%character%/%md5%.%ext%";

		Filename fn(format);
		settings->setValue("Save/character_multiple", "multiple");
		QList<QMap<QString, Token>> replaces = fn.expandTokens(img->tokens(profile), settings);

		REQUIRE(replaces.count() == 2);
		REQUIRE(replaces[0]["artist"].toString() == QString("artist1"));
		REQUIRE(replaces[0]["copyright"].toString() == QString("crossover"));
		REQUIRE(replaces[0]["character"].toString() == QString("character1"));
		REQUIRE(replaces[1]["artist"].toString() == QString("artist1"));
		REQUIRE(replaces[1]["copyright"].toString() == QString("crossover"));
		REQUIRE(replaces[1]["character"].toString() == QString("character2"));
	}
	SECTION("JavaScript expands a merged variable independently of its base token")
	{
		settings->setValue("Save/character_multiple", "multiple");
		const Filename merged("javascript:merged_character");
		const Filename both("javascript:character + merged_character");
		REQUIRE(merged.expandTokens(img->tokens(profile), settings).size() == 2);
		REQUIRE(both.expandTokens(img->tokens(profile), settings).size() == 4);
	}
	SECTION("ExpandTokensMatrix")
	{
		QString format = "%artist%/%copyright%/%character%/%md5%.%ext%";

		Filename fn(format);
		settings->setValue("Save/character_multiple", "multiple");
		settings->setValue("Save/copyright_multiple", "multiple");
		QList<QMap<QString, Token>> replaces = fn.expandTokens(img->tokens(profile), settings);

		REQUIRE(replaces.count() == 4);
		REQUIRE(replaces[0]["artist"].toString() == QString("artist1"));
		REQUIRE(replaces[0]["copyright"].toString() == QString("copyright1"));
		REQUIRE(replaces[0]["character"].toString() == QString("character1"));
		REQUIRE(replaces[1]["artist"].toString() == QString("artist1"));
		REQUIRE(replaces[1]["copyright"].toString() == QString("copyright1"));
		REQUIRE(replaces[1]["character"].toString() == QString("character2"));
		REQUIRE(replaces[2]["artist"].toString() == QString("artist1"));
		REQUIRE(replaces[2]["copyright"].toString() == QString("copyright2"));
		REQUIRE(replaces[2]["character"].toString() == QString("character1"));
		REQUIRE(replaces[3]["artist"].toString() == QString("artist1"));
		REQUIRE(replaces[3]["copyright"].toString() == QString("copyright2"));
		REQUIRE(replaces[3]["character"].toString() == QString("character2"));
	}

	SECTION("IsValid")
	{
		REQUIRE(Filename("").isValid() == false);
		REQUIRE(Filename("%md5%").isValid() == false);
		REQUIRE(Filename("toto").isValid() == false);
		REQUIRE(Filename("%toto% %md5%.%ext%").isValid() == false);
		REQUIRE(Filename("%md5%.%ext%").isValid() == true);
		REQUIRE(Filename("%id%.%ext%").isValid() == false);
		REQUIRE(Filename("%website%/%id%.%ext%").isValid() == true);
		REQUIRE(Filename("%artist%/%copyright%/%character%/%md5%.%ext%").isValid() == true);
		REQUIRE(Filename("javascript:md5 + '.' + ext;").isValid() == true);
		REQUIRE(Filename("%md5% %date:format=yyyy-MM-dd%.%ext%").isValid() == true);
		REQUIRE(Filename("%md5% (%num%).%ext%").isValid() == true);

		REQUIRE(Filename("%gallery.id%/%md5%.%ext%").isValid() == true);
		REQUIRE(Filename("%toto.id%/%md5%.%ext%").isValid() == false);

		QString out;
		Filename("%toto%.%ext%").isValid(profile, &out);
		REQUIRE(out.isEmpty() == false);
	}

	SECTION("UseShorterCopyright")
	{
		details["tags_copyright"] = "test test_2";

		settings->setValue("Save/copyright_useshorter", true);
		img = ImageFactory::build(site, details, profile);
		assertPath(profile, img, "%copyright%", "test");

		settings->setValue("Save/copyright_multiple", "keepAll");
		settings->setValue("Save/copyright_useshorter", false);
		img = ImageFactory::build(site, details, profile);
		assertPath(profile, img, "%copyright%", "test test_2");

		details["tags_copyright"] = "test_2 test";

		settings->setValue("Save/copyright_useshorter", true);
		img = ImageFactory::build(site, details, profile);
		assertPath(profile, img, "%copyright%", "test");
	}

	SECTION("ConditionalsTag")
	{
		settings->setValue("Filenames/0_fn", "%md5%.%ext%");
		settings->setValue("Filenames/0_dir", QDir::homePath());
		settings->setValue("Filenames/0_cond", "tag7");
		settings->setValue("Filenames/1_fn", "%id% %md5%.%ext%");
		settings->setValue("Filenames/1_dir", QDir::homePath());
		settings->setValue("Filenames/1_cond", "");
		settings->setValue("Filenames/2_fn", "%id% %md5%.%ext%");
		settings->setValue("Filenames/2_dir", QDir::homePath());
		settings->setValue("Filenames/2_cond", "character1");

		assertPath(profile, img, "%artist%/%copyright%/%character%/%md5%.%ext%", "7331 1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("ConditionalsMultipleTags")
	{
		settings->setValue("Filenames/0_fn", "%md5%.%ext%");
		settings->setValue("Filenames/0_dir", QDir::homePath());
		settings->setValue("Filenames/0_cond", "tag7");
		settings->setValue("Filenames/1_fn", "%id% %md5%.%ext%");
		settings->setValue("Filenames/1_dir", QDir::homePath());
		settings->setValue("Filenames/1_cond", "tag1 tag8");

		assertPath(profile, img, "%artist%/%copyright%/%character%/%md5%.%ext%", "7331 1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("ConditionalsToken")
	{
		settings->setValue("Filenames/0_fn", "%md5%.%ext%");
		settings->setValue("Filenames/0_dir", QDir::homePath());
		settings->setValue("Filenames/0_cond", "%model%");
		settings->setValue("Filenames/1_fn", "%id% %md5%.%ext%");
		settings->setValue("Filenames/1_dir", QDir::homePath());
		settings->setValue("Filenames/1_cond", "%character%");

		assertPath(profile, img, "%artist%/%copyright%/%character%/%md5%.%ext%", "7331 1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("ConditionalsMeta")
	{
		settings->setValue("Filenames/0_fn", "explicit %md5%.%ext%");
		settings->setValue("Filenames/0_dir", QDir::homePath());
		settings->setValue("Filenames/0_cond", "rating:explicit");
		settings->setValue("Filenames/1_fn", "safe %md5%.%ext%");
		settings->setValue("Filenames/1_dir", QDir::homePath());
		settings->setValue("Filenames/1_cond", "rating:safe");

		assertPath(profile, img, "%artist%/%copyright%/%character%/%md5%.%ext%", "safe 1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("ConditionalsCustom")
	{
		settings->setValue("Save/Customs/custom1", "tag4 tag7");
		settings->setValue("Save/Customs/custom2", "tag1");

		settings->setValue("Filenames/0_fn", "%md5%.%ext%");
		settings->setValue("Filenames/0_dir", QDir::homePath());
		settings->setValue("Filenames/0_cond", "%custom1%");
		settings->setValue("Filenames/1_fn", "%id% %md5%.%ext%");
		settings->setValue("Filenames/1_dir", QDir::homePath());
		settings->setValue("Filenames/1_cond", "%custom2%");

		assertPath(profile, img, "%artist%/%copyright%/%character%/%md5%.%ext%", "7331 1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}
	SECTION("ConditionalsJavascript")
	{
		settings->setValue("Filenames/0_fn", "%md5%.%ext%");
		settings->setValue("Filenames/0_dir", QDir::homePath());
		settings->setValue("Filenames/0_cond", "javascript:width > 2000");
		settings->setValue("Filenames/1_fn", "%id% %md5%.%ext%");
		settings->setValue("Filenames/1_dir", QDir::homePath());
		settings->setValue("Filenames/1_cond", "javascript:'");
		settings->setValue("Filenames/2_fn", "%id% %md5%.%ext%");
		settings->setValue("Filenames/2_dir", QDir::homePath());
		settings->setValue("Filenames/2_cond", "javascript:width > 400");

		assertPath(profile, img, "%artist%/%copyright%/%character%/%md5%.%ext%", "7331 1bc29b36f623ba82aaf6724fd3b16718.jpg");
	}

	SECTION("Customs")
	{
		settings->setValue("Save/Customs/custom1", "tag1 character1");
		settings->setValue("Save/Customs/custom2", "tag3 tag4");

		assertPath(profile, img, "%custom1%", "tag1 character1");
		assertPath(profile, img, "%custom2%", "tag3");
	}

	SECTION("ReplaceBlanks")
	{
		settings->setValue("Save/separator", "+");

		settings->setValue("Save/replaceblanks", false);
		assertPath(profile, img, "%all%", "tag1+tag2+tag3+test tag1+test tag2+test tag3+artist1+character1+character2+copyright1+copyright2", "", false);
		assertPath(profile, img, "%allo%", "tag1 tag2 tag3 test_tag1 test_tag2 test_tag3 artist1 character1 character2 copyright1 copyright2", "", false);
		assertPath(profile, img, "javascript:all", "tag1+tag2+tag3+test tag1+test tag2+test tag3+artist1+character1+character2+copyright1+copyright2", "", false);
		assertPath(profile, img, "javascript:allo", "tag1 tag2 tag3 test_tag1 test_tag2 test_tag3 artist1 character1 character2 copyright1 copyright2", "", false);

		settings->setValue("Save/replaceblanks", true);
		assertPath(profile, img, "%all%", "tag1+tag2+tag3+test_tag1+test_tag2+test_tag3+artist1+character1+character2+copyright1+copyright2", "", false);
		assertPath(profile, img, "%allo%", "tag1 tag2 tag3 test_tag1 test_tag2 test_tag3 artist1 character1 character2 copyright1 copyright2", "", false);
		assertPath(profile, img, "javascript:all", "tag1+tag2+tag3+test_tag1+test_tag2+test_tag3+artist1+character1+character2+copyright1+copyright2", "", false);
		assertPath(profile, img, "javascript:allo", "tag1 tag2 tag3 test_tag1 test_tag2 test_tag3 artist1 character1 character2 copyright1 copyright2", "", false);
	}

	SECTION("Command")
	{
		Filename fn("curl -F \"user[name]=User\" -F \"user[password]=1234\" -F \"post[tags]=%all%\" -F \"post[rating]=%rating%\" -F \"post[file]=@%path%\" localhost:9000/post/create");

		REQUIRE(fn.path(*img, profile, "", 0, Filename::None) == QStringList() << "curl -F \"user[name]=User\" -F \"user[password]=1234\" -F \"post[tags]=tag1 tag2 tag3 test_tag1 test_tag2 test_tag3 artist1 character1 character2 copyright1 copyright2\" -F \"post[rating]=safe\" -F \"post[file]=@%path%\" localhost:9000/post/create");
	}

	SECTION("FilenameWithMultipleUnderscores")
	{
		details["file_url"] = "https://test.com/img/__fubuki_kantai_collection_drawn_by_minosu__23d36b216c1a3f4e219c4642e221e1a2.jpg";
		details["sample_url"] = "https://test.com/sample/__fubuki_kantai_collection_drawn_by_minosu__23d36b216c1a3f4e219c4642e221e1a2.jpg";
		details["preview_url"] = "https://test.com/preview/__fubuki_kantai_collection_drawn_by_minosu__23d36b216c1a3f4e219c4642e221e1a2.jpg";
		img = ImageFactory::build(site, details, profile);

		assertPath(profile, img, "%filename%", "__fubuki_kantai_collection_drawn_by_minosu__23d36b216c1a3f4e219c4642e221e1a2");
	}

	SECTION("NeedTemporaryFile")
	{
		QMap<QString, Token> tokens;

		tokens =
		{
			{ "md5", Token("", "") },
			{ "filesize", Token(0, 0) },
			{ "id", Token(0, 0) },
		};
		REQUIRE(Filename("%md5%.%ext%").needTemporaryFile(tokens));
		REQUIRE(Filename("%id% (%filesize%).%ext%").needTemporaryFile(tokens));
		REQUIRE(!Filename("%id%.%ext%").needTemporaryFile(tokens));

		tokens =
		{
			{ "md5", Token("1bc29b36f623ba82aaf6724fd3b16718", "") },
			{ "filesize", Token(123, 0) },
			{ "id", Token(456, 0) },
		};
		REQUIRE(!Filename("%md5%.%ext%").needTemporaryFile(tokens));
		REQUIRE(!Filename("%id% (%filesize%).%ext%").needTemporaryFile(tokens));
		REQUIRE(!Filename("%id%.%ext%").needTemporaryFile(tokens));
	}

	SECTION("NeedExactTags")
	{
		REQUIRE(Filename("%md5%.%ext%").needExactTags(nullptr, settings) == 0);
		REQUIRE(Filename("%md5%.%ext%").needExactTags(site, settings) == 0);
		REQUIRE(Filename("javascript:md5 + '.' + ext").needExactTags(nullptr, settings) == 2);
		REQUIRE(Filename("%character% %md5%.%ext%").needExactTags(nullptr, settings) == 1);
		REQUIRE(Filename("%all:includenamespace% %md5%.%ext%").needExactTags(nullptr, settings) == 1);
		REQUIRE(Filename("%merged_character% %md5%.%ext%").needExactTags(nullptr, settings) == 1);
		REQUIRE(Filename("%websites% %md5%.%ext%").needExactTags(nullptr, settings) == 0);

		Filename filename("%filename%.%ext%");
		REQUIRE(filename.needExactTags() == 0);
		REQUIRE(filename.needExactTags(QStringList() << "filename") == 2);

		Filename date("%date%.%ext%");
		REQUIRE(date.needExactTags() == 0);
		REQUIRE(date.needExactTags(QStringList() << "date") == 2);
	}

	SECTION("EscapeMethod")
	{
		details["md5"] = "good'ol' md5";
		img = ImageFactory::build(site, details, profile);

		Filename fn("INSERT INTO test (%id:escape%, %md5:escape%, %ext:escape%);");
		fn.setEscapeMethod([](const QVariant &val) { return QString("'%1'").arg(val.toString().replace("'", "''")); });

		REQUIRE(fn.path(*img, profile).first() == QString("INSERT INTO test ('7331', 'good''ol'' md5', 'jpg');"));
	}
}
