#include <QFile>
#include <QList>
#include <QScopedPointer>
#include "downloader/download-query-group.h"
#include "downloader/download-query-image.h"
#include "downloader/download-query-loader.h"
#include "models/profile.h"
#include "models/site.h"
#include "tabs/downloads-tab.h"
#include "catch.h"
#include "source-helpers.h"


TEST_CASE("DownloadsTab")
{
	setupSource("Gelbooru (0.2)");
	setupSite("Gelbooru (0.2)", "gelbooru.com");

	const QScopedPointer<Profile> profile(makeProfile());
	Site *site = profile->getSites().value("gelbooru.com");
	REQUIRE(site != nullptr);

	SECTION("Use the last position when adding the same download again")
	{
		DownloadQueryGroup waiting(QStringList() << "waiting", 12, 100, 100, QStringList(), false, site, "%md5%.%ext%", "");
		DownloadQueryGroup started(QStringList() << "started", 12, 100, 100, QStringList(), false, site, "%md5%.%ext%", "");
		started.progressVal = 10;

		DownloadsTab tab(profile.data(), nullptr, nullptr);
		tab.batchAddGroup(waiting);
		tab.batchAddGroup(started);

		waiting.previousPage.page = 11;
		started.previousPage.page = 11;
		tab.batchAddGroup(waiting);
		tab.batchAddGroup(started);

		const QString path = "tests/resources/downloads-tab-test.igl";
		REQUIRE(tab.saveLinkList(path));
		QList<DownloadQueryImage> images;
		QList<DownloadQueryGroup> groups;
		REQUIRE(DownloadQueryLoader::load(path, images, groups, profile.data()));
		QFile::remove(path);

		REQUIRE(groups.count() == 2);
		REQUIRE(groups[0].previousPage.page == 11);
		REQUIRE(groups[1].previousPage.page == 0);
	}
}
