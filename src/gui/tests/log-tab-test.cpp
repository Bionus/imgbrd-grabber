#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include "catch.h"
#include "tabs/log-tab.h"


TEST_CASE("LogTab")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	QSettings settings(dir.filePath("settings.ini"), QSettings::IniFormat);

	SECTION("The default history is bounded")
	{
		LogTab tab(&settings);
		const auto *log = tab.findChild<QPlainTextEdit*>("labelLog");
		REQUIRE(log != nullptr);
		REQUIRE(log->maximumBlockCount() == 5000);
	}

	SECTION("The log keeps the newest entries and applies changes immediately")
	{
		settings.setValue("Log/shownEntries", 2);
		LogTab tab(&settings);
		const auto *log = tab.findChild<QPlainTextEdit*>("labelLog");
		REQUIRE(log != nullptr);
		tab.write("first");
		tab.write("second");
		tab.write("third");
		REQUIRE(log->toPlainText() == "second\nthird");

		settings.setValue("Log/shownEntries", 0);
		tab.applySettings(&settings);
		REQUIRE(log->maximumBlockCount() == 0);
		tab.write("fourth");
		REQUIRE(log->toPlainText() == "second\nthird\nfourth");

		settings.setValue("Log/shownEntries", 1);
		tab.applySettings(&settings);
		REQUIRE(log->toPlainText() == "fourth");
	}

	SECTION("Clearing the tab keeps it ready for new entries")
	{
		LogTab tab(&settings);
		const auto *log = tab.findChild<QPlainTextEdit*>("labelLog");
		auto *clear = tab.findChild<QPushButton*>("buttonClear");
		REQUIRE(log != nullptr);
		REQUIRE(clear != nullptr);
		tab.write("before");
		clear->click();
		REQUIRE(log->toPlainText().isEmpty());
		tab.write("after");
		REQUIRE(log->toPlainText() == "after");
	}
}
