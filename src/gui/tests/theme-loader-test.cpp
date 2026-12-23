#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPalette>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <cmath>
#include "catch.h"
#include "helpers.h"
#include "theme-loader.h"


static double luminance(const QColor &color)
{
	const auto linear = [](double channel) {
		return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
	};
	return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
}

static void setAccentColor(const QColor &color)
{
	QPalette palette = qApp->palette();
	palette.setColor(QPalette::Accent, color);
	qApp->setPalette(palette);
}

static void createTheme(const QString &path, const QByteArray &css)
{
	REQUIRE(QDir().mkpath(path + "/img"));

	QFile file(path + "/style.css");
	REQUIRE(file.open(QFile::Truncate | QFile::WriteOnly | QFile::Text));
	file.write(css);
	file.close();

	// One image of an accent color, and one of another color
	QImage image(4, 4, QImage::Format_ARGB32);
	image.fill(QColor("#1A72BB"));
	REQUIRE(image.save(path + "/img/focus.png"));
	image.fill(QColor("#DFE1E2"));
	REQUIRE(image.save(path + "/img/normal.png"));
}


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

	SECTION("Accent shades keep the luminance of the reference color")
	{
		const QColor reference("#346792");
		for (const QString &accent : { "#0078D4", "#E81123", "#FFB900", "#107C10", "#8764B8", "#767676" }) {
			const QColor shade = ThemeLoader::accentShade(reference, QColor(accent));
			REQUIRE(qAbs(luminance(shade) - luminance(reference)) < 0.01);
		}
	}

	SECTION("Accent shades take the hue of the accent color")
	{
		const QColor accent("#E81123");
		const QColor shade = ThemeLoader::accentShade(QColor("#346792"), accent);
		REQUIRE(qAbs(shade.hsvHue() - accent.hsvHue()) <= 2);
	}

	SECTION("Accent shades of a grey accent color are grey")
	{
		const QColor shade = ThemeLoader::accentShade(QColor("#346792"), QColor("#767676"));
		REQUIRE(shade.red() == shade.green());
		REQUIRE(shade.green() == shade.blue());
	}

	SECTION("Accent shades are only emphasized for muted accent colors")
	{
		const QColor reference("#346792");

		const QColor grey("#767676");
		const double luminanceGrey = luminance(ThemeLoader::accentShade(reference, grey));
		REQUIRE(luminance(ThemeLoader::accentShade(reference, grey, 1)) > luminanceGrey + 0.1);
		REQUIRE(luminance(ThemeLoader::accentShade(reference, grey, -1)) < luminanceGrey - 0.05);

		const QColor blue("#0078D4");
		REQUIRE(ThemeLoader::accentShade(reference, blue, 1).name() == ThemeLoader::accentShade(reference, blue).name());
		REQUIRE(ThemeLoader::accentShade(reference, blue, -1).name() == ThemeLoader::accentShade(reference, blue).name());
	}

	SECTION("System accent color")
	{
		QStandardPaths::setTestModeEnabled(true);
		const QPalette palette = qApp->palette();
		const QString path = tmpDir.path() + "/Accent";

		SECTION("A transparent icon keeps its original URL and a missing theme clears the stylesheet")
		{
			createTheme(path, "/* @accent-colors #1A72BB */\nQCheckBox::indicator { image: url(img/focus.png); }\n");
			QImage icon(4, 4, QImage::Format_ARGB32);
			icon.fill(Qt::transparent);
			REQUIRE(icon.save(path + "/img/focus.png"));
			settings.setValue("Interface/scaleFontSize", false);
			ThemeLoader loader(tmpDir.path() + "/", &settings);
			REQUIRE(loader.setTheme("Accent"));
			REQUIRE(qApp->styleSheet().contains("url(" + path + "/img/focus.png)"));
			REQUIRE_FALSE(loader.setTheme("Missing"));
			REQUIRE(qApp->styleSheet().isEmpty());
		}

		SECTION("Replace the accent colors of a theme")
		{
			createTheme(path, "/* @accent-colors #346792 #1A72BB */\nQWidget { background: #346792; color: #DFE1E2; }\nQLineEdit:focus { border: 1px solid #1A72BB; }\nQCheckBox::indicator { image: url(img/normal.png); }\nQCheckBox::indicator:focus { image: url(img/focus.png); }\n");
			setAccentColor(QColor("#E81123"));
			const QColor accent = qApp->palette().color(QPalette::Accent);

			ThemeLoader loader(tmpDir.path() + "/", &settings);
			REQUIRE(loader.setTheme("Accent"));
			const QString css = qApp->styleSheet();

			REQUIRE(css.contains("background: " + ThemeLoader::accentShade(QColor("#346792"), accent).name() + ";"));
			REQUIRE(css.contains("border: 1px solid " + ThemeLoader::accentShade(QColor("#1A72BB"), accent).name() + ";"));
			REQUIRE(css.contains("color: #DFE1E2;"));
			REQUIRE(css.contains("url(" + path + "/img/normal.png)"));

			// Images of an accent color are replaced by tinted copies
			const QRegularExpressionMatch image = QRegularExpression("url\\(([^)]+focus\\.png)\\)").match(css);
			REQUIRE(image.hasMatch());
			REQUIRE(!image.captured(1).startsWith(path));
			REQUIRE(QImage(image.captured(1)).pixelColor(0, 0).name() == ThemeLoader::accentShade(QColor("#1A72BB"), accent).name());

			qApp->setStyleSheet("");
		}

		SECTION("Emphasize borders and images for muted accent colors")
		{
			createTheme(path, "/* @accent-colors #346792 #1A72BB */\nQWidget { background: #1A72BB; }\nQLineEdit:focus { border: 1px solid #1A72BB; }\nQCheckBox::indicator:focus { image: url(img/focus.png); }\n");
			setAccentColor(QColor("#767676"));
			const QColor accent = qApp->palette().color(QPalette::Accent);
			const QString fill = ThemeLoader::accentShade(QColor("#1A72BB"), accent).name();
			const QString stroke = ThemeLoader::accentShade(QColor("#1A72BB"), accent, 1).name();
			REQUIRE(fill != stroke);

			ThemeLoader loader(tmpDir.path() + "/", &settings);
			REQUIRE(loader.setTheme("Accent"));
			const QString css = qApp->styleSheet();

			REQUIRE(css.contains("background: " + fill + ";"));
			REQUIRE(css.contains("border: 1px solid " + stroke + ";"));

			const QRegularExpressionMatch image = QRegularExpression("url\\(([^)]+focus\\.png)\\)").match(css);
			REQUIRE(image.hasMatch());
			REQUIRE(QImage(image.captured(1)).pixelColor(0, 0).name() == stroke);

			qApp->setStyleSheet("");
		}

		SECTION("Reload the theme when the accent color changes")
		{
			createTheme(path, "/* @accent-colors #346792 #1A72BB */\nQWidget { background: #346792; }\n");
			setAccentColor(QColor("#E81123"));

			ThemeLoader loader(tmpDir.path() + "/", &settings);
			REQUIRE(loader.setTheme("Accent"));
			REQUIRE(qApp->styleSheet().contains("background: " + ThemeLoader::accentShade(QColor("#346792"), QColor("#E81123")).name() + ";"));

			setAccentColor(QColor("#107C10"));
			REQUIRE(qApp->styleSheet().contains("background: " + ThemeLoader::accentShade(QColor("#346792"), QColor("#107C10")).name() + ";"));

			qApp->setStyleSheet("");
		}

		SECTION("Keep themes without accent colors unchanged")
		{
			createTheme(path, "QWidget { background: #346792; }\nQCheckBox::indicator:focus { image: url(img/focus.png); }\n");
			setAccentColor(QColor("#E81123"));

			ThemeLoader loader(tmpDir.path() + "/", &settings);
			REQUIRE(loader.setTheme("Accent"));
			const QString css = qApp->styleSheet();

			REQUIRE(css.contains("background: #346792;"));
			REQUIRE(css.contains("url(" + path + "/img/focus.png)"));

			qApp->setStyleSheet("");
		}

		qApp->setPalette(palette);
		QStandardPaths::setTestModeEnabled(false);
	}
}
