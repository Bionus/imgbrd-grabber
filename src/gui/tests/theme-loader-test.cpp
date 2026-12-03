#include <QDir>
#include <QSettings>
#include <QTemporaryDir>
#include "catch.h"
#include "helpers.h"
#include "theme-loader.h"


TEST_CASE("ThemeLoader")
{
	QTemporaryDir tmpDir;
	REQUIRE(tmpDir.isValid());
	QSettings settings(tmpDir.filePath("settings.ini"), QSettings::IniFormat);

	SECTION("List built-in themes first, in a fixed order")
	{
		QDir dir(tmpDir.path());
		for (const QString &theme : { "Custom", "OldDark", "Dark", "Another", "Default", "Light" }) {
			REQUIRE(dir.mkdir(theme));
		}

		ThemeLoader loader(tmpDir.path() + "/", &settings);
		REQUIRE(loader.getAllThemes() == QStringList { "Default", "Light", "Dark", "OldDark", "Another", "Custom" });
	}

	SECTION("List custom themes even without built-in ones")
	{
		QDir dir(tmpDir.path());
		REQUIRE(dir.mkdir("Custom"));
		REQUIRE(dir.mkdir("Dark"));

		ThemeLoader loader(tmpDir.path() + "/", &settings);
		REQUIRE(loader.getAllThemes() == QStringList { "Dark", "Custom" });
	}

	SECTION("Migrate the old QDarkStyleSheet theme to OldDark")
	{
		settings.setValue("theme", "QDarkStyleSheet");
		ThemeLoader::migrateSettings(&settings);
		REQUIRE(settings.value("theme").toString() == QString("OldDark"));
	}

	SECTION("Keep other themes unchanged during migration")
	{
		settings.setValue("theme", "Custom");
		ThemeLoader::migrateSettings(&settings);
		REQUIRE(settings.value("theme").toString() == QString("Custom"));
	}

	SECTION("Themes with an explicit color scheme override the system one")
	{
		settings.setValue("theme", "Dark");
		REQUIRE(isDarkTheme(&settings));

		settings.setValue("theme", "OldDark");
		REQUIRE(isDarkTheme(&settings));

		settings.setValue("theme", "Light");
		REQUIRE(!isDarkTheme(&settings));
	}
}
