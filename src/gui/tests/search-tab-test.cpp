#include <QCoreApplication>
#include <QElapsedTimer>
#include <QList>
#include <QScopedPointer>
#include <QSettings>
#include <QSharedPointer>
#include "custom-network-access-manager.h"
#include "models/page.h"
#include "models/profile.h"
#include "models/site.h"
#include "tabs/tag-tab.h"
#include "catch.h"
#include "source-helpers.h"


class TestTagTab : public TagTab
{
	public:
		using TagTab::TagTab;

		void setPage(int page) { ui_spinPage->setValue(page); }
		QSharedPointer<Page> lastPage(const QString &site) const { return m_pages.value(site).last(); }

		bool waitForResults() const
		{
			QElapsedTimer timer;
			timer.start();
			while (timer.elapsed() < 10000) {
				QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

				bool loaded = true;
				for (const auto &pages : m_pages) {
					loaded = loaded && pages.last()->isLoaded();
				}
				if (loaded) {
					return true;
				}
			}
			return false;
		}
};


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
		TestTagTab tab(profile.data(), nullptr, nullptr);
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
		REQUIRE(tab.waitForResults());
	}
}
