#include <QScopedPointer>
#include <QSettings>
#include <QSignalSpy>
#include "custom-network-access-manager.h"
#include "models/api/api.h"
#include "models/filtering/post-filter.h"
#include "models/image.h"
#include "models/page.h"
#include "models/page-api.h"
#include "models/profile.h"
#include "models/site.h"
#include "models/source.h"
#include "tags/tag.h"
#include "catch.h"
#include "source-helpers.h"


class TestPageApi : public PageApi
{
	public:
		using PageApi::PageApi;
		using PageApi::addImage;
};


TEST_CASE("PageApi")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");

	setupSource("Gelbooru (0.2)");
	setupSite("Gelbooru (0.2)", "gelbooru.com");

	QString path = "tests/resources/sites/Danbooru (2.0)/danbooru.donmai.us/defaults.ini";
	QSettings settings(path, QSettings::IniFormat);
	settings.setValue("auth/pseudo", "user");
	settings.setValue("auth/apiKey", "test-api-key");
	settings.setValue("download/throttle_retry", 0);
	settings.setValue("download/throttle_max_retries", 2);
	settings.sync();

	const QScopedPointer<Profile> pProfile(makeProfile());
	auto *profile = pProfile.data();

	QList<Site*> sites { profile->getSites().value("danbooru.donmai.us") };
	REQUIRE(sites[0] != nullptr);

	SECTION("ParseUrlBasic")
	{
		Site *site = profile->getSites().value("gelbooru.com");
		REQUIRE(site != nullptr);

		QStringList tags = QStringList() << "test" << "tag";
		Page page(profile, site, sites, tags);
		PageApi pageApi(&page, profile, site, site->getApis().first(), tags);

		REQUIRE(pageApi.url().toString() == QString("https://gelbooru.com/index.php?page=dapi&s=post&q=index&limit=25&pid=0&tags=test tag"));
	}

	SECTION("ParseUrlLogin")
	{
		Site *site = sites.first();

		QStringList tags = QStringList() << "test" << "tag";
		Page page(profile, site, sites, tags);
		PageApi pageApi(&page, profile, site, site->getApis().first(), tags);

		REQUIRE(pageApi.url().toString() == QString("https://danbooru.donmai.us/posts.xml?limit=25&page=1&tags=test tag&login=user&api_key=test-api-key"));
	}

	SECTION("ParseUrlAltPage")
	{
		Site *site = sites.first();

		QStringList tags = QStringList() << "test" << "tag";
		Page prevPage(profile, site, sites, tags, 1000);
		Page page(profile, site, sites, tags, 1001);
		PageApi pageApi(&page, profile, site, site->getApis().first(), tags, 1001);
		pageApi.setLastPage(prevPage.pageInformation());

		REQUIRE(pageApi.url().toString() == QString("https://danbooru.donmai.us/posts.xml?limit=25&page=b0&tags=test tag&login=user&api_key=test-api-key"));
	}

	SECTION("ContinueSearchAfterFilteredPage")
	{
		Site *site = profile->getSites().value("gelbooru.com");
		REQUIRE(site != nullptr);
		site->setAutoLogin(false);

		const QStringList tags = QStringList() << "test" << "tag";
		const PostFilter filter(QStringList() << "rating:explicit");
		Page page(profile, site, sites, tags);

		// All the images of the page are filtered
		PageApi previous(&page, profile, site, site->getApis().first(), tags, 11, 100, filter);
		QSignalSpy previousSpy(&previous, SIGNAL(finishedLoading(PageApi*, PageApi::LoadResult)));
		CustomNetworkAccessManager::NextFiles.enqueue("tests/resources/pages/gelbooru.com/results.xml");
		previous.load();
		REQUIRE(previousSpy.wait());
		REQUIRE(previous.images().isEmpty());
		REQUIRE(previous.filteredImageCount() == 20);
		REQUIRE(previous.imagesCount() == 2249332);

		// Their IDs and dates are still known
		const PageInformation information = previous.pageInformation();
		REQUIRE(information.minId == 3889484);
		REQUIRE(information.maxId == 3889506);
		REQUIRE(!information.minDate.isEmpty());
		REQUIRE(information.minDate <= information.maxDate);

		// The next page starts after the last ID
		PageInformation otherInformation {};
		otherInformation.page = 11;
		otherInformation.minId = 1234;
		TestPageApi next(&page, profile, site, site->getApis().first(), tags, 12, 100, filter, false, nullptr, 0, otherInformation);
		next.setLastPage(information);
		REQUIRE(next.url().toString() == QString("https://gelbooru.com/index.php?page=dapi&s=post&q=index&limit=100&pid=0&tags=test tag id%3A%3C3889484"));

		// Its counts include the previous pages
		QSignalSpy nextSpy(&next, SIGNAL(finishedLoading(PageApi*, PageApi::LoadResult)));
		CustomNetworkAccessManager::NextFiles.enqueue("tests/resources/pages/gelbooru.com/results.xml");
		next.load();
		REQUIRE(nextSpy.wait());
		REQUIRE(next.imagesCount() == 2249332 + 11 * 100);
		REQUIRE(next.pagesCount() == 22494 + 11);
		REQUIRE(next.hasNext());

		// Images without ID or date are ignored
		const QMap<QString, QString> details {{ "file_url", "https://gelbooru.com/images/test.jpg" }};
		next.addImage(QSharedPointer<Image>::create(site, details, profile, &page));
		REQUIRE(next.pageInformation().minId == 3889484);
		REQUIRE(next.pageInformation().minDate == information.minDate);

		// No IDs are kept once the page is cleared
		next.clear();
		REQUIRE(next.pageInformation().minId == 0);
		REQUIRE(next.pageInformation().maxId == 0);
	}

	SECTION("ContinueSearchPageCount")
	{
		Site *site = profile->getSites().value("gelbooru.com");
		REQUIRE(site != nullptr);
		site->setAutoLogin(false);

		Api *api = nullptr;
		for (Api *siteApi : site->getApis()) {
			if (siteApi->getName() == QLatin1String("Html")) {
				api = siteApi;
			}
		}
		REQUIRE(api != nullptr);

		PageInformation information {};
		information.page = 477;
		information.minId = 1234;

		const QStringList tags = QStringList() << "test" << "tag";
		Page page(profile, site, sites, tags);
		PageApi pageApi(&page, profile, site, api, tags, 478, 100, PostFilter(), false, nullptr, 0, information);
		REQUIRE(pageApi.url().toString() == QString("https://gelbooru.com/index.php?page=post&s=list&tags=test tag id%3A%3C1234&pid=0"));

		// The site has 53555 pages left, including this one
		QSignalSpy spy(&pageApi, SIGNAL(finishedLoading(PageApi*, PageApi::LoadResult)));
		CustomNetworkAccessManager::NextFiles.enqueue("tests/resources/pages/gelbooru.com/results.html");
		pageApi.load();
		REQUIRE(spy.wait());
		REQUIRE(pageApi.pagesCount() == 53555 + 477);
		REQUIRE(pageApi.hasNext());
	}

	SECTION("ContinueSearchUntilLastPage")
	{
		Site *site = profile->getSites().value("gelbooru.com");
		REQUIRE(site != nullptr);
		site->setAutoLogin(false);

		PageInformation information {};
		information.page = 11;
		information.minId = 1234;

		// The site has 150 images left, so 2 pages of 100 or a single page of 200
		const int perPage = GENERATE(100, 200);
		const QStringList tags = QStringList() << "test" << "tag";
		Page page(profile, site, sites, tags);
		PageApi pageApi(&page, profile, site, site->getApis().first(), tags, 12, perPage, PostFilter(), false, nullptr, 0, information);
		QSignalSpy spy(&pageApi, SIGNAL(finishedLoading(PageApi*, PageApi::LoadResult)));
		CustomNetworkAccessManager::NextFiles.enqueue("tests/resources/pages/gelbooru.com/results-last-pages.xml");
		pageApi.load();
		REQUIRE(spy.wait());
		REQUIRE(pageApi.imagesCount() == 11 * perPage + 150);
		REQUIRE(pageApi.hasNext() == (perPage == 100));
	}

	SECTION("RateLimitRetriesAreBounded")
	{
		Site *site = sites.first();
		const QString statusCode = GENERATE(QString("429"), QString("503"), QString("509"));
		CustomNetworkAccessManager::NextFiles.enqueue(statusCode);
		CustomNetworkAccessManager::NextFiles.enqueue(statusCode);
		CustomNetworkAccessManager::NextFiles.enqueue(statusCode);

		QStringList tags = QStringList() << "test";
		Page page(profile, site, sites, tags);
		PageApi pageApi(&page, profile, site, site->getApis().first(), tags);
		QSignalSpy spy(&pageApi, SIGNAL(finishedLoading(PageApi*, PageApi::LoadResult)));

		pageApi.load();
		REQUIRE(spy.wait());

		const QList<QVariant> arguments = spy.takeFirst();
		REQUIRE(arguments.at(1).value<PageApi::LoadResult>() == PageApi::LoadResult::Error);
		REQUIRE(pageApi.errors().contains("Rate limit reached after 2 retries (HTTP " + statusCode + ")."));
		REQUIRE(CustomNetworkAccessManager::NextFiles.isEmpty());
	}
}
