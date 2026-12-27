#include <QDateTime>
#include <QLabel>
#include <QScopedPointer>
#include "catch.h"
#include "mixed-settings.h"
#include "models/profile.h"
#include "models/site.h"
#include "source-helpers.h"
#include "sources/sources-settings-window.h"


TEST_CASE("Testing Pixiv credentials reports a cached login in the source dialog")
{
	setupSource("Pixiv");
	setupSite("Pixiv", "www.pixiv.net");
	const QScopedPointer<Profile> profile(makeProfile());
	Site *site = profile->getSites().value("www.pixiv.net");
	REQUIRE(site != nullptr);
	site->settings()->setValue("auth/accessToken", "cached");
	site->settings()->setValue("auth/refreshToken", "refresh");
	site->settings()->setValue("auth/accessTokenExpiration", QDateTime::currentDateTimeUtc().addSecs(3600));
	site->syncSettings();
	site->loadConfig();

	SourcesSettingsWindow window(profile.data(), site);
	const auto *status = window.findChild<QLabel*>("labelTestLogin");
	REQUIRE(status != nullptr);
	window.testLogin();
	REQUIRE(site->isLoggedIn());
	REQUIRE(status->text() == "<i>Success!</i>");
}
