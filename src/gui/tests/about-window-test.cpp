#include <QLabel>
#include "about-window.h"
#include "catch.h"


TEST_CASE("AboutWindow")
{
	SECTION("Show the current application version")
	{
		// Destroyed at the end of the test, as its update check would use the test files of the next ones
		const AboutWindow window("1.2.3", nullptr);
		const auto *labelCurrent = window.findChild<QLabel*>("labelCurrent");

		REQUIRE(labelCurrent->text().startsWith("1.2.3"));
	}
}
