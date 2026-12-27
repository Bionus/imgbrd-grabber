#include <QFile>
#include <QNetworkCookie>
#include <QScopeGuard>
#include <QScopedPointer>
#include <QSettings>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include "custom-network-access-manager.h"
#include "downloader/file-downloader.h"
#include "functions.h"
#include "models/profile.h"
#include "models/site.h"
#include "models/source.h"
#include "network/network-reply.h"
#include "network/persistent-cookie-jar.h"
#include "tags/tag.h"
#include "catch.h"
#include "source-helpers.h"


TEST_CASE("Site verification challenges")
{
	// Serve only local synthetic replies so we can exercise the HTTP headers and cookie jar.
	QTcpServer server;
	REQUIRE(server.listen(QHostAddress::LocalHost));
	const QString host = "127.0.0.1:" + QString::number(server.serverPort());
	const QUrl url("http://" + host + "/posts.xml");
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	setupSource("Danbooru (2.0)");
	const QScopedPointer<Profile> profile(makeProfile());
	Source source("tests/resources/sites/Danbooru (2.0)");
	REQUIRE(source.isValid());
	Site site(host, source.getEngine(), dir.path(), profile.data());
	site.setAutoLogin(false);
	site.setSetting("download/throttle_page", 0, 1);
	site.loadConfig();

	const auto restore = qScopeGuard([testMode = isTestModeEnabled()] { setTestModeEnabled(testMode); });
	setTestModeEnabled(false);
	QByteArray response = "403 Forbidden\r\nServer: cloudflare\r\nContent-Type: text/html\r\n\r\n<html><script>window._cf_chl_opt = {};</script></html>";
	const QByteArray postData = "tags=cat";
	QList<QByteArray> requests;
	QPointer<QTcpSocket> delayed;
	QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
		QTcpSocket *socket = server.nextPendingConnection();
		QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket]() {
			// A POST body can arrive separately from its headers.
			const auto pending = socket->peek(socket->bytesAvailable());
			const auto headerEnd = pending.indexOf("\r\n\r\n");
			if (headerEnd < 0 || (pending.startsWith("POST ") && pending.size() < headerEnd + 4 + postData.size())) {
				return;
			}
			requests.append(socket->readAll());
			if (requests.last().startsWith("GET /slow ") && requests.size() == 2) {
				delayed = socket;
				return;
			}
			socket->write("HTTP/1.1 " + response);
			socket->disconnectFromHost();
		});
	});

	SECTION("Detection requires both the per-site setting and a WebView handler")
	{
		const bool enabled = GENERATE(true, false);
		site.setSetting("challengeDetection", enabled, false);
		bool prompted = false;
		if (!enabled) {
			QObject::connect(profile.data(), &Profile::webChallengeRequested, &site, [&](Site *) { prompted = true; });
		}
		auto *reply = site.get(url, Site::List);
		QSignalSpy done(reply, &NetworkReply::finished);
		REQUIRE(done.wait());
		REQUIRE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 403);
		REQUIRE_FALSE(prompted);
		REQUIRE(requests.size() == 1);
	}

	site.setSetting("challengeDetection", true, false);
	QSignalSpy prompts(profile.data(), &Profile::webChallengeRequested);
	SECTION("A proxied permission denial or a synchronous login lookup cannot open a dialog")
	{
		const bool login = GENERATE(true, false);
		if (!login) {
			response = "403 Forbidden\r\nServer: cloudflare\r\nContent-Type: text/html\r\n\r\n<html>Blocked</html>";
		}
		auto *reply = site.get(url, login ? Site::UnknownType : Site::List);
		QSignalSpy done(reply, &NetworkReply::finished);
		REQUIRE(done.wait());
		REQUIRE(prompts.isEmpty());
		REQUIRE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 403);
	}
	SECTION("Disabling detection during a request rejects the challenge without prompting")
	{
		QObject::connect(&server, &QTcpServer::newConnection, &site, [&site]() {
			site.setSetting("challengeDetection", false, false);
		});
		auto *reply = site.get(url, Site::List);
		QSignalSpy done(reply, &NetworkReply::finished);
		REQUIRE(done.wait());
		REQUIRE(prompts.isEmpty());
		REQUIRE(reply->error() == QNetworkReply::ContentAccessDenied);
		REQUIRE(reply->readAll().isEmpty());
		REQUIRE(requests.size() == 1);
	}
	SECTION("A verified POST retries once with the original body")
	{
		auto *reply = site.post(url, postData, Site::List);
		QSignalSpy done(reply, &NetworkReply::finished);
		REQUIRE(prompts.wait());
		REQUIRE(done.isEmpty());
		response = "200 OK\r\nContent-Type: text/xml\r\n\r\n<posts/>";
		site.finishWebChallenge(true);
		REQUIRE(done.wait());
		REQUIRE(reply->readAll() == "<posts/>");
		REQUIRE(prompts.size() == 1);
		REQUIRE(requests.size() == 2);
		for (const auto &request : requests) {
			REQUIRE(request.startsWith("POST /posts.xml "));
			REQUIRE(request.endsWith("\r\n\r\n" + postData));
		}
	}
	SECTION("A fresh site cookie is used on the one retry")
	{
		response = "503 Service Unavailable\r\nCf-Mitigated: challenge\r\n\r\n";
		const QString selector = GENERATE(QString("page=dapi&s=post&q=index"), QString("page=post&s=list"));
		const QUrl route = url.resolved(QUrl("/index.php?" + selector));
		auto *reply = site.get(QUrl(route.toString() + "&api_key=secret&tags=private#fragment"), Site::List);
		QSignalSpy done(reply, &NetworkReply::finished);
		REQUIRE(prompts.wait());
		REQUIRE(prompts.first().at(1).toUrl() == route);
		REQUIRE(reply->isRunning());
		REQUIRE(done.isEmpty());
		REQUIRE(site.cookieJar()->setCookiesFromUrl({ QNetworkCookie("verified", "yes") }, url));
		response = "200 OK\r\nContent-Type: text/xml\r\n\r\n<posts/>";
		site.finishWebChallenge(true);
		REQUIRE(done.wait());
		REQUIRE(reply->readAll() == "<posts/>");
		REQUIRE(requests.size() == 2);
		REQUIRE(requests.last().contains("verified=yes"));
		REQUIRE(requests.last().contains("api_key=secret&tags=private"));
		REQUIRE(prompts.size() == 1);
	}
	SECTION("Verification frees the only transfer slot for a login lookup")
	{
		site.setSetting("download/simultaneous", 1, 10);
		site.loadConfig();
		auto *blocked = site.get(url, Site::List);
		QSignalSpy done(blocked, &NetworkReply::finished);
		REQUIRE(prompts.wait());
		response = "200 OK\r\n\r\nlogin";
		auto *lookup = site.get(url.resolved(QUrl("/login")), Site::UnknownType);
		QSignalSpy lookupDone(lookup, &NetworkReply::finished);
		REQUIRE(lookupDone.wait());
		REQUIRE(lookup->readAll() == "login");
		REQUIRE(done.isEmpty());
		response = "200 OK\r\n\r\n<posts/>";
		site.finishWebChallenge(true);
		REQUIRE(done.wait());
		REQUIRE(blocked->readAll() == "<posts/>");
		REQUIRE(requests.size() == 3);
	}
	SECTION("An in-flight response arriving after verification gets its own retry")
	{
		auto *first = site.get(url, Site::List);
		QSignalSpy firstDone(first, &NetworkReply::finished);
		REQUIRE(prompts.wait());
		auto *slow = site.get(url.resolved(QUrl("/slow")), Site::List);
		QSignalSpy slowDone(slow, &NetworkReply::finished);
		REQUIRE(QTest::qWaitFor([&]() { return !delayed.isNull(); }));
		const QByteArray challenge = response;
		response = "200 OK\r\n\r\n<posts/>";
		site.finishWebChallenge(true);
		REQUIRE(firstDone.wait());
		delayed->write("HTTP/1.1 " + challenge);
		delayed->disconnectFromHost();
		REQUIRE(slowDone.wait());
		REQUIRE(slow->readAll() == "<posts/>");
		REQUIRE(prompts.size() == 1);
		REQUIRE(requests.size() == 4);
	}
	SECTION("A challenge larger than the file buffer never reaches the destination")
	{
		response = "200 OK\r\n\r\n<html><script>window._cf_chl_opt = {};</script>" + QByteArray(256 * 1024, 'x') + "</html>";
		QFile destination(dir.filePath("image.jpg"));
		FileDownloader downloader(false);
		QSignalSpy saved(&downloader, &FileDownloader::success);
		auto *reply = site.get(url, Site::Img);
		QSignalSpy progress(reply, &NetworkReply::downloadProgress);
		REQUIRE(downloader.start(reply, destination.fileName()));
		REQUIRE(prompts.wait());
		REQUIRE(destination.size() == 0);
		REQUIRE(progress.isEmpty());
		const QByteArray image(256 * 1024, 'y');
		response = "200 OK\r\n\r\n" + image;
		site.finishWebChallenge(true);
		REQUIRE(saved.wait());
		REQUIRE_FALSE(progress.isEmpty());
		REQUIRE(progress.last().first().toLongLong() == image.size());
		REQUIRE(destination.open(QFile::ReadOnly));
		REQUIRE(destination.readAll() == image);
	}
	SECTION("Concurrent responses share one prompt and aborting one never retries it")
	{
		auto *first = site.get(url, Site::List);
		auto *second = site.get(url, Site::List);
		QSignalSpy firstDone(first, &NetworkReply::finished);
		QSignalSpy secondDone(second, &NetworkReply::finished);
		QSignalSpy firstBlocked(first, &NetworkReply::challengeDetected);
		QSignalSpy secondBlocked(second, &NetworkReply::challengeDetected);
		REQUIRE(firstBlocked.wait());
		if (secondBlocked.isEmpty()) {
			REQUIRE(secondBlocked.wait());
		}
		REQUIRE(prompts.size() == 1);
		first->abort();
		REQUIRE(firstDone.size() == 1);
		REQUIRE(first->error() == QNetworkReply::OperationCanceledError);
		site.finishWebChallenge(true);
		REQUIRE(secondDone.wait());
		REQUIRE(second->error() == QNetworkReply::ContentAccessDenied);
		REQUIRE(second->errorString() == "Website verification required.");
		REQUIRE(second->readAll().isEmpty());
		REQUIRE(firstDone.size() == 1);
		REQUIRE(prompts.size() == 1);
		REQUIRE(requests.size() == 3);
	}
	SECTION("Closing the window does not prompt again for a fallback API")
	{
		auto *reply = site.get(url, Site::List);
		QSignalSpy done(reply, &NetworkReply::finished);
		REQUIRE(prompts.wait());
		site.finishWebChallenge(false);
		REQUIRE(done.size() == 1);
		REQUIRE_FALSE(reply->isRunning());
		reply->abort();
		REQUIRE(done.size() == 1);
		auto *fallback = site.get(url.resolved(QUrl("/posts.json")), Site::List);
		QSignalSpy fallbackDone(fallback, &NetworkReply::finished);
		REQUIRE(fallbackDone.wait());
		REQUIRE(prompts.size() == 1);
		REQUIRE(requests.size() == 2);
	}
	SECTION("Broken XML and ordinary HTML are left to the parser")
	{
		const QByteArray body = GENERATE(QByteArray("<posts><broken>"), QByteArray("<html><title>Login</title></html>"));
		response = "200 OK\r\nContent-Type: text/html\r\n\r\n" + body;
		auto *reply = site.get(url, Site::List);
		QSignalSpy done(reply, &NetworkReply::finished);
		REQUIRE(done.wait());
		REQUIRE(reply->readAll() == body);
		REQUIRE(prompts.isEmpty());
	}
}

TEST_CASE("Site")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");

	const QScopedPointer<Profile> pProfile(makeProfile());
	auto *profile = pProfile.data();

	Site *site = profile->getSites().value("danbooru.donmai.us");
	REQUIRE(site != nullptr);

	SECTION("DefaultApis")
	{
		QSettings settings("tests/resources/sites/Danbooru (2.0)/danbooru.donmai.us/defaults.ini", QSettings::IniFormat);
		settings.setValue("sources/usedefault", false);
		settings.setValue("sources/source_1", "");
		settings.setValue("sources/source_2", "");
		settings.setValue("sources/source_3", "");
		settings.setValue("sources/source_4", "");

		Source source("tests/resources/sites/Danbooru (2.0)");
		Site site("danbooru.donmai.us", &source, profile);

		REQUIRE(site.getApis().count() == 3);
	}

	SECTION("NoApis")
	{
		QSettings settings("tests/resources/sites/Danbooru (2.0)/danbooru.donmai.us/defaults.ini", QSettings::IniFormat);
		settings.setValue("sources/usedefault", false);
		settings.setValue("sources/source_1", "1");
		settings.setValue("sources/source_2", "2");
		settings.setValue("sources/source_3", "3");
		settings.setValue("sources/source_4", "4");

		Source source("tests/resources/sites/Danbooru (2.0)");
		Site site("danbooru.donmai.us", &source, profile);

		REQUIRE(site.getApis().count() == 0);
	}

	SECTION("FixUrlBasic")
	{
		REQUIRE(site->fixUrl("") == QUrl());
		REQUIRE(site->fixUrl("http://test.com/dir/toto.jpg") == QUrl("http://test.com/dir/toto.jpg"));
		REQUIRE(site->fixUrl("http://danbooru.donmai.us/dir/toto.jpg") == QUrl("https://danbooru.donmai.us/dir/toto.jpg"));
		REQUIRE(site->fixUrl("//test.com/dir/toto.jpg") == QUrl("https://test.com/dir/toto.jpg"));
	}
	SECTION("FixUrlRoot")
	{
		REQUIRE(site->fixUrl("/dir/toto.jpg") == QUrl("https://danbooru.donmai.us/dir/toto.jpg"));
		REQUIRE(site->fixUrl("dir/toto.jpg") == QUrl("https://danbooru.donmai.us/dir/toto.jpg"));
	}
	SECTION("FixUrlRelative")
	{
		REQUIRE(site->fixUrl("dir/toto.jpg", QUrl("https://test.com/dir/")) == QUrl("https://test.com/dir/dir/toto.jpg"));
		REQUIRE(site->fixUrl("toto.jpg", QUrl("https://test.com/dir/file.html")) == QUrl("https://test.com/dir/toto.jpg"));
		REQUIRE(site->fixUrl("toto.jpg", QUrl("https://test.com/dir/")) == QUrl("https://test.com/dir/toto.jpg"));
	}

	SECTION("GetSites")
	{
		QList<Site*> sites;

		sites = profile->getFilteredSites(QStringList() << "danbooru.donmai.us");
		REQUIRE(sites.count() == 1);
		REQUIRE(sites.first()->url() == QString("danbooru.donmai.us"));
		REQUIRE(sites.first()->type() == QString("Danbooru (2.0)"));

		sites = profile->getFilteredSites(QStringList() << "test (does not exist)" << "danbooru.donmai.us");
		REQUIRE(sites.count() == 1);
		REQUIRE(sites.first()->url() == QString("danbooru.donmai.us"));
		REQUIRE(sites.first()->type() == QString("Danbooru (2.0)"));
	}

	SECTION("Cookies")
	{
		QList<QNetworkCookie> cookies;
		cookies.append(QNetworkCookie("test_name_1", "test_value_1"));
		cookies.append(QNetworkCookie("test_name_2", "test_value_2"));

		QList<QVariant> cookiesVariant;
		cookiesVariant.reserve(cookies.count());
		for (const QNetworkCookie &cookie : cookies) {
			cookiesVariant.append(cookie.toRawForm());
		}
		QSettings siteSettings("tests/resources/sites/Danbooru (2.0)/danbooru.donmai.us/defaults.ini", QSettings::IniFormat);
		siteSettings.setValue("cookies", cookiesVariant);
		siteSettings.sync();

		site->loadConfig();
		QList<QNetworkCookie> siteCookies(site->cookies());

		REQUIRE(siteCookies.count() == cookies.count());
		REQUIRE(siteCookies[0].name() == cookies[0].name());
		REQUIRE(siteCookies[0].value() == cookies[0].value());
		REQUIRE(siteCookies[1].name() == cookies[1].name());
		REQUIRE(siteCookies[1].value() == cookies[1].value());
	}

	SECTION("LoginNone")
	{
		// Prepare settings
		QSettings siteSettings("tests/resources/sites/Danbooru (2.0)/danbooru.donmai.us/defaults.ini", QSettings::IniFormat);
		siteSettings.setValue("login/parameter", true);
		site->loadConfig();

		// Wait for login
		QSignalSpy spy(site, SIGNAL(loggedIn(Site*, Site::LoginResult)));
		QTimer::singleShot(0, site, SLOT(login()));
		REQUIRE(spy.wait());

		// Get result
		QList<QVariant> arguments = spy.takeFirst();
		Site::LoginResult result = arguments.at(1).value<Site::LoginResult>();

		REQUIRE(result == Site::LoginResult::Impossible);
	}

	SECTION("LoginGet")
	{
		// FIXME: with the new auth system, you can't override auth information like this
		return;

		// Prepare settings
		QSettings siteSettings("tests/resources/sites/Danbooru (2.0)/danbooru.donmai.us/defaults.ini", QSettings::IniFormat);
		siteSettings.setValue("auth/pseudo", "user");
		siteSettings.setValue("auth/password", "somepassword");
		siteSettings.setValue("login/type", "get");
		siteSettings.setValue("login/get/pseudo", "name");
		siteSettings.setValue("login/get/password", "password");
		siteSettings.setValue("login/get/url", "/session/new");
		siteSettings.setValue("login/get/cookie", "_danbooru_session");
		site->loadConfig();

		CustomNetworkAccessManager::NextFiles.enqueue("tests/resources/pages/danbooru.donmai.us/login.html");

		// Wait for login
		QSignalSpy spy(site, SIGNAL(loggedIn(Site*, Site::LoginResult)));
		QTimer *timer = new QTimer();
		timer->setSingleShot(true);
		QObject::connect(timer, &QTimer::timeout, [=]() {
			site->login(true);
		});
		timer->start(0);
		REQUIRE(spy.wait());

		// Get result
		QList<QVariant> arguments = spy.takeFirst();
		Site::LoginResult result = arguments.at(1).value<Site::LoginResult>();

		REQUIRE(result == Site::LoginResult::Error);

		delete timer;
	}

	SECTION("LoginPost")
	{
		// Prepare settings
		QSettings siteSettings("tests/resources/sites/Danbooru (2.0)/danbooru.donmai.us/defaults.ini", QSettings::IniFormat);
		siteSettings.setValue("auth/pseudo", "user");
		siteSettings.setValue("auth/password", "somepassword");
		siteSettings.setValue("login/type", "session");
		siteSettings.setValue("login/post/pseudo", "name");
		siteSettings.setValue("login/post/password", "password");
		siteSettings.setValue("login/post/url", "/session");
		siteSettings.setValue("login/post/cookie", "_danbooru_session");
		site->loadConfig();

		// Wait for login
		QSignalSpy spy(site, SIGNAL(loggedIn(Site*, Site::LoginResult)));
		QTimer *timer = new QTimer();
		timer->setSingleShot(true);
		QObject::connect(timer, &QTimer::timeout, [=]() {
			site->login(true);
		});
		timer->start(0);
		REQUIRE(spy.wait());

		// Get result
		QList<QVariant> arguments = spy.takeFirst();
		Site::LoginResult result = arguments.at(1).value<Site::LoginResult>();

		REQUIRE(result == Site::LoginResult::Error);

		delete timer;
	}
}
