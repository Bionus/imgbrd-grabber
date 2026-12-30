#include <QCoreApplication>
#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QScopedPointer>
#include <QSettings>
#include <QSharedPointer>
#include <functional>
#include "custom-network-access-manager.h"
#include "downloader/download-query-group.h"
#include "models/page.h"
#include "models/profile.h"
#include "models/site.h"
#include "tabs/favorites-tab.h"
#include "tabs/pool-tab.h"
#include "tabs/tag-tab.h"
#include "catch.h"
#include "source-helpers.h"


template <class Tab>
class TestTab : public Tab
{
	public:
		using Tab::Tab;

		void setPage(int page) { this->ui_spinPage->setValue(page); }
		QSharedPointer<Page> lastPage(const QString &site) const { return this->m_pages.value(site).last(); }

		bool waitForResults() const
		{
			QElapsedTimer timer;
			timer.start();
			while (timer.elapsed() < 10000) {
				QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

				bool loaded = true;
				for (const auto &pages : this->m_pages) {
					loaded = loaded && pages.last()->isLoaded();
				}
				if (loaded) {
					return true;
				}
			}
			return false;
		}
};

/**
 * Load the 11th page of Gelbooru, fail to load the 12th one, retry, and download it.
 */
template <class Tab>
void testRetryAndGetPage(TestTab<Tab> &tab, const std::function<void()> &search, const QString &tags)
{
	const QString resultsFile = "tests/resources/pages/gelbooru.com/results.xml";
	const QString url = "https://gelbooru.com/index.php?page=dapi&s=post&q=index&limit=100&pid=0&tags=" + tags + " id%3A%3C3889484";

	QObject context;
	QList<DownloadQueryGroup> groups;
	QObject::connect(&tab, &SearchTab::batchAddGroup, &context, [&groups](const DownloadQueryGroup &group) { groups.append(group); });

	tab.setImagesPerPage(100);
	tab.setPostFilter(QStringList() << "no_such_tag"); // Do not load any thumbnail
	tab.setPage(11);

	CustomNetworkAccessManager::NextFiles.enqueue(resultsFile);
	search();
	REQUIRE(tab.waitForResults());
	REQUIRE(tab.lastPage("gelbooru.com")->pageInformation().minId == 3889484);

	// No file to answer this page
	tab.nextPage();
	REQUIRE(tab.lastPage("gelbooru.com")->url().toString() == url);
	REQUIRE(tab.waitForResults());
	REQUIRE(tab.lastPage("gelbooru.com")->pageImageCount() == 0);

	CustomNetworkAccessManager::NextFiles.enqueue(resultsFile);
	tab.load();
	REQUIRE(tab.lastPage("gelbooru.com")->url().toString() == url);
	REQUIRE(tab.waitForResults());
	REQUIRE(tab.lastPage("gelbooru.com")->pageImageCount() > 0);

	// The download starts from the same post
	tab.getPage();
	REQUIRE(groups.count() == 1);
	REQUIRE(groups.first().page == 12);
	REQUIRE(groups.first().perpage == 100);
	REQUIRE(groups.first().previousPage.page == 11);
	REQUIRE(groups.first().previousPage.minId == 3889484);
}


TEST_CASE("SearchTab")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");
	setupSource("Gelbooru (0.2)");
	setupSite("Gelbooru (0.2)", "gelbooru.com");

	const QScopedPointer<Profile> profile(makeProfile());
	profile->getSettings()->setValue("useregexfortags", false);

	Site *gelbooru = profile->getSites().value("gelbooru.com");
	Site *danbooru = profile->getSites().value("danbooru.donmai.us");
	REQUIRE(gelbooru != nullptr);
	REQUIRE(danbooru != nullptr);
	gelbooru->setAutoLogin(false);
	danbooru->setAutoLogin(false);

	SECTION("Continue each site from its own last page")
	{
		TestTab<TagTab> tab(profile.data(), nullptr, nullptr);
		tab.setSources(QList<Site*> { gelbooru, danbooru });
		tab.setImagesPerPage(100);
		tab.setPostFilter(QStringList() << "no_such_tag"); // Do not load any thumbnail
		tab.setPage(11);

		CustomNetworkAccessManager::NextFiles.enqueue("tests/resources/pages/gelbooru.com/results.xml");
		CustomNetworkAccessManager::NextFiles.enqueue("tests/resources/pages/danbooru.donmai.us/pack-loader-2-1.xml");
		tab.setTags("test");
		REQUIRE(tab.waitForResults());
		REQUIRE(tab.lastPage("gelbooru.com")->pageInformation().minId == 3889484);
		REQUIRE(tab.lastPage("danbooru.donmai.us")->pageInformation().minId == 3283107);

		// The next page of Gelbooru does not use the last ID of Danbooru, which finished loading after it
		tab.nextPage();
		REQUIRE(tab.lastPage("gelbooru.com")->page() == 12);
		REQUIRE(tab.lastPage("gelbooru.com")->url().toString() == QString("https://gelbooru.com/index.php?page=dapi&s=post&q=index&limit=100&pid=0&tags=test id%3A%3C3889484"));
	}

	SECTION("Retry and download a page past the limit in a tag tab")
	{
		TestTab<TagTab> tab(profile.data(), nullptr, nullptr);
		tab.setSources(QList<Site*> { gelbooru });
		testRetryAndGetPage<TagTab>(tab, [&tab]() { tab.setTags("test"); }, "test");
	}

	SECTION("Retry and download a page past the limit in a favorites tab")
	{
		TestTab<FavoritesTab> tab(profile.data(), nullptr, nullptr);
		tab.setSources(QList<Site*> { gelbooru });
		testRetryAndGetPage<FavoritesTab>(tab, [&tab]() { tab.setTags("test"); }, "test");
	}

	SECTION("Retry and download a page past the limit in a pool tab")
	{
		TestTab<PoolTab> tab(profile.data(), nullptr, nullptr);
		tab.setSources(QList<Site*> { danbooru }); // The site of the pool does not have to be selected
		testRetryAndGetPage<PoolTab>(tab, [&tab]() { tab.setPool(123, "gelbooru.com"); }, "pool%3A123");

		// The download uses the loaded pool, even if the fields changed
		QObject context;
		DownloadQueryGroup group;
		QObject::connect(&tab, &SearchTab::batchAddGroup, &context, [&group](const DownloadQueryGroup &g) { group = g; });
		tab.setSite("danbooru.donmai.us");
		tab.setImagesPerPage(50);
		tab.getPage();
		REQUIRE(group.site == gelbooru);
		REQUIRE(group.query.tags == QStringList("pool:123"));
		REQUIRE(group.perpage == 100);
	}

	SECTION("Reload a page past the limit after endless scrolling")
	{
		TestTab<TagTab> tab(profile.data(), nullptr, nullptr);
		tab.setSources(QList<Site*> { gelbooru });
		tab.setImagesPerPage(20); // Scrolling stops at incomplete pages
		tab.setPostFilter(QStringList() << "no_such_tag"); // Do not load any thumbnail
		tab.setPage(51);

		for (int i = 0; i < 3; ++i) {
			CustomNetworkAccessManager::NextFiles.enqueue("tests/resources/pages/gelbooru.com/results.xml");
		}
		tab.setTags("test");
		REQUIRE(tab.waitForResults());
		tab.nextPage();
		REQUIRE(tab.waitForResults());
		tab.endlessLoad();
		REQUIRE(tab.lastPage("gelbooru.com")->page() == 53);
		REQUIRE(tab.waitForResults());

		tab.load();
		REQUIRE(tab.lastPage("gelbooru.com")->page() == 52);
		REQUIRE(tab.lastPage("gelbooru.com")->url().toString() == QString("https://gelbooru.com/index.php?page=dapi&s=post&q=index&limit=20&pid=0&tags=test id%3A%3C3889484"));
	}

	SECTION("Download a page without a previous page")
	{
		TestTab<TagTab> tab(profile.data(), nullptr, nullptr);
		tab.setSources(QList<Site*> { gelbooru });
		tab.setImagesPerPage(100);
		tab.setPostFilter(QStringList() << "no_such_tag"); // Do not load any thumbnail
		tab.setPage(2);

		QObject context;
		DownloadQueryGroup group;
		QObject::connect(&tab, &SearchTab::batchAddGroup, &context, [&group](const DownloadQueryGroup &g) { group = g; });

		CustomNetworkAccessManager::NextFiles.enqueue("tests/resources/pages/gelbooru.com/results.xml");
		tab.setTags("test");
		REQUIRE(tab.waitForResults());

		// Start from the first post of the page
		tab.getPage();
		REQUIRE(group.page == 2);
		REQUIRE(group.previousPage.page == 2);
		REQUIRE(group.previousPage.maxId == 3889506);

		// The position of this page cannot be used for another one
		tab.setPage(3);
		tab.getPage();
		REQUIRE(group.page == 3);
		REQUIRE(group.previousPage.page == 0);
	}

	SECTION("Use the link to the next page of an empty page")
	{
		setupSource("E-Hentai");
		setupSite("E-Hentai", "e-hentai.org");
		const QScopedPointer<Profile> ehentaiProfile(makeProfile());
		ehentaiProfile->getSettings()->setValue("useregexfortags", false);
		Site *ehentai = ehentaiProfile->getSites().value("e-hentai.org");
		REQUIRE(ehentai != nullptr);
		ehentai->setAutoLogin(false);

		TestTab<TagTab> tab(ehentaiProfile.data(), nullptr, nullptr);
		tab.setSources(QList<Site*> { ehentai });

		CustomNetworkAccessManager::NextFiles.enqueue("tests/resources/pages/e-hentai.org/empty-page.html");
		tab.setTags("test");
		REQUIRE(tab.waitForResults());
		REQUIRE(tab.lastPage("e-hentai.org")->pageImageCount() == 0);

		tab.nextPage();
		REQUIRE(tab.lastPage("e-hentai.org")->url().toString() == QString("https://e-hentai.org/?f_search=test&next=123456"));
	}
}
