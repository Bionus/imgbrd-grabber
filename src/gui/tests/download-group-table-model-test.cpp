#include <QList>
#include <QScopedPointer>
#include "download-group-table-model.h"
#include "downloader/download-query-group.h"
#include "models/profile.h"
#include "models/site.h"
#include "catch.h"
#include "source-helpers.h"


TEST_CASE("DownloadGroupTableModel")
{
	setupSource("Gelbooru (0.2)");
	setupSite("Gelbooru (0.2)", "gelbooru.com");

	const QScopedPointer<Profile> profile(makeProfile());
	Site *site = profile->getSites().value("gelbooru.com");
	REQUIRE(site != nullptr);

	SECTION("Forget the previous page when editing the page")
	{
		DownloadQueryGroup group(QStringList() << "test", 12, 100, 100, QStringList(), false, site, "%md5%.%ext%", "");
		group.previousPage.page = 11;
		group.previousPage.minId = 3889484;

		QList<DownloadQueryGroup> downloads { group };
		DownloadGroupTableModel model(profile.data(), downloads);

		// Other columns and unchanged values
		REQUIRE(model.setData(model.index(0, 5), "50"));
		REQUIRE(model.setData(model.index(0, 3), "12"));
		REQUIRE(downloads.first().previousPage.page == 11);

		REQUIRE(model.setData(model.index(0, 3), "13"));
		REQUIRE(downloads.first().page == 13);
		REQUIRE(downloads.first().previousPage.page == 0);
	}
}
