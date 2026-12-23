#include <QDesktopServices>
#include <QNetworkRequest>
#include <QOAuth2AuthorizationCodeFlow>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryFile>
#include <QTest>
#include <QTextBrowser>
#include <QUrlQuery>
#include "auth/oauth2-auth.h"
#include "custom-network-access-manager.h"
#include "logger.h"
#include "login/oauth2-login.h"
#include "mixed-settings.h"
#include "models/profile.h"
#include "models/site.h"
#include "models/source.h"
#include "models/source-engine.h"
#include "network/network-manager.h"
#include "catch.h"
#include "source-helpers.h"


void testLogin(const QString &type, const QString &clientAuthentication, const QString &url, Login::Result expected, const QString &expectedHeader, Site *site, NetworkManager *manager)
{
	MixedSettings *settings = site->settings();
	settings->setValue("auth/consumerKey", "consumerKey");
	settings->setValue("auth/consumerSecret", "consumerSecret");
	settings->setValue("auth/accessToken", "");
	settings->setValue("auth/refreshToken", "");

	OAuth2Auth auth("oauth2", type, "/token", "/authorization", "/redirect", "", clientAuthentication);
	OAuth2Login login(&auth, site, manager, settings);

	REQUIRE(login.isTestable());

	CustomNetworkAccessManager::NextFiles.enqueue(url);

	QSignalSpy spy(&login, SIGNAL(loggedIn(Login::Result)));
	login.login();
	REQUIRE(spy.wait());

	QList<QVariant> arguments = spy.takeFirst();
	Login::Result result = arguments.at(0).value<Login::Result>();

	REQUIRE(result == expected);

	if (!expectedHeader.isEmpty()) {
		QNetworkRequest req;
		login.complementRequest(&req);

		REQUIRE(QString(req.rawHeader("Authorization")) == expectedHeader);
	}
}

TEST_CASE("OAuth2Login")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");

	const QScopedPointer<Profile> profile(makeProfile());
	Site *site = profile->getSites().value("danbooru.donmai.us");
	REQUIRE(site != nullptr);

	NetworkManager accessManager;

	SECTION("NonTestable")
	{
		OAuth2Auth auth("oauth2", "password", "", "", "", "");
		OAuth2Login login(&auth, site, &accessManager, site->settings());

		REQUIRE(!login.isTestable());
	}

	SECTION("Refresh login fails immediately without a token")
	{
		OAuth2Auth auth("oauth2", "refresh_token", "/token", "", "", "");
		OAuth2Login login(&auth, site, &accessManager, site->settings());
		QSignalSpy result(&login, &Login::loggedIn);
		login.login();
		REQUIRE(result.size() == 1);
		REQUIRE(result.first().first().value<Login::Result>() == Login::Failure);
	}

	SECTION("Removing the site cancels its scheduled refresh")
	{
		auto *settings = site->settings();
		settings->setValue("auth/accessToken", "current");
		settings->setValue("auth/refreshToken", "refresh");
		settings->setValue("auth/accessTokenExpiration", QDateTime::currentDateTimeUtc().addMSecs(400));
		OAuth2Auth auth("oauth2", "refresh_token", "/token", "", "", "");
		OAuth2Login login(&auth, site, &accessManager, settings);
		QSignalSpy result(&login, &Login::loggedIn);
		login.login();
		REQUIRE(result.size() == 1);
		REQUIRE(result.first().first().value<Login::Result>() == Login::Success);
		profile->removeSite(site);
		CustomNetworkAccessManager::NextFiles.enqueue("tests/resources/oauth2/ok.json");
		QTest::qWait(500);
		const bool unused = !CustomNetworkAccessManager::NextFiles.isEmpty();
		CustomNetworkAccessManager::NextFiles.clear();
		REQUIRE(unused);
	}

	SECTION("Browser PKCE requests a challenge and saves the granted token")
	{
		auto *settings = site->settings();
		settings->setValue("auth/consumerKey", "test-client");
		OAuth2Auth auth("oauth2", "pkce", "/token", "https://example.invalid/authorize", "", "");
		OAuth2Login login(&auth, site, &accessManager, settings);
		// Intercept the outgoing URL and simulate Qt's grant without a browser or a token server.
		QTextBrowser browser;
		QSignalSpy urls(&browser, &QTextBrowser::anchorClicked);
		QDesktopServices::setUrlHandler("https", &browser, "anchorClicked");
		const auto restore = qScopeGuard([]() { QDesktopServices::unsetUrlHandler("https"); });
		QSignalSpy result(&login, &Login::loggedIn);
		login.login();
		REQUIRE(urls.size() == 1);
		const QUrlQuery query(urls.first().first().toUrl());
		REQUIRE(query.queryItemValue("code_challenge_method") == "S256");
		REQUIRE(query.queryItemValue("code_challenge").size() == 43);
		REQUIRE_FALSE(query.hasQueryItem("code_verifier"));

		auto *flow = login.findChild<QOAuth2AuthorizationCodeFlow*>();
		REQUIRE(flow != nullptr);
		flow->setToken("granted");
		emit flow->statusChanged(QAbstractOAuth::Status::Granted);
		REQUIRE(result.size() == 1);
		REQUIRE(result.first().first().value<Login::Result>() == Login::Success);
		REQUIRE(settings->value("auth/accessToken").toString() == "granted");
	}

	SECTION("LoginSuccess")
	{
		testLogin("client_credentials", "header", "tests/resources/oauth2/ok.json", Login::Result::Success, "Bearer test_token", site, &accessManager);
		testLogin("client_credentials", "body", "tests/resources/oauth2/ok_in_response.json", Login::Result::Success, "Bearer test_token", site, &accessManager);
		testLogin("password", "body", "tests/resources/oauth2/ok.json", Login::Result::Success, "Bearer test_token", site, &accessManager);
	}

	SECTION("TokensAreNotLogged")
	{
		const QString accessToken = "test_token";
		const QString refreshToken = "test_refresh_token";
		QTemporaryFile response;
		REQUIRE(response.open());
		response.write(QString(R"({"token_type":"bearer","access_token":"%1","refresh_token":"%2"})")
			.arg(accessToken, refreshToken)
			.toUtf8());
		response.close();

		Logger &logger = Logger::getInstance();

		logger.setLogLevel(Logger::Debug);
		QSignalSpy logSpy(&logger, SIGNAL(newLog(QString)));

		testLogin("client_credentials", "body", response.fileName(), Login::Result::Success, QString(), site, &accessManager);
		logger.setLogLevel(Logger::Info);

		QString capturedLogs;
		for (const QList<QVariant> &entry : logSpy) {
			capturedLogs += entry.at(0).toString() + '\n';
		}

		REQUIRE(capturedLogs.contains("Successfully received OAuth2 access token"));
		REQUIRE(capturedLogs.contains("Successfully received OAuth2 refresh token"));
		REQUIRE_FALSE(capturedLogs.contains(accessToken));
		REQUIRE_FALSE(capturedLogs.contains(refreshToken));
	}

	SECTION("LoginFailure")
	{
		testLogin("client_credentials", "header", "404", Login::Result::Failure, QString(), site, &accessManager);
		testLogin("client_credentials", "body", "tests/resources/oauth2/no_token_type.json", Login::Result::Failure, QString(), site, &accessManager);
		testLogin("password", "body", "tests/resources/oauth2/wrong_token_type.json", Login::Result::Failure, QString(), site, &accessManager);
	}
}

TEST_CASE("Pixiv browser login")
{
	setupSource("Pixiv");
	setupSite("Pixiv", "www.pixiv.net");
	const QScopedPointer<Profile> profile(makeProfile());
	Site *site = profile->getSites().value("www.pixiv.net");
	REQUIRE(site != nullptr);
	auto *auth = dynamic_cast<OAuth2Auth*>(site->getSourceEngine()->getAuths().value("oauth2_pkce"));
	REQUIRE(auth != nullptr);

	NetworkManager manager;
	MixedSettings *settings = site->settings();
	settings->setValue("auth/accessToken", "old_access");
	settings->setValue("auth/refreshToken", "old_refresh");
	OAuth2Login login(auth, site, &manager, settings);
	QSignalSpy spy(&login, &Login::loggedIn);
	const QUrl url = login.startPixivLogin();
	const QUrl origin("https://accounts.pixiv.net/login");
	const QUrl callback("pixiv://account/login?code=test_code");

	SECTION("Each attempt has a fresh S256 challenge")
	{
		const QUrlQuery query(url);
		REQUIRE(url.adjusted(QUrl::RemoveQuery) == QUrl(auth->authorizationUrl()));
		REQUIRE(query.queryItemValue("client") == "pixiv-android");
		REQUIRE(query.queryItemValue("code_challenge_method") == "S256");
		const QString challenge = query.queryItemValue("code_challenge");
		REQUIRE(challenge.size() == 43);
		REQUIRE_FALSE(query.hasQueryItem("code_verifier"));
		REQUIRE(QUrlQuery(login.startPixivLogin()).queryItemValue("code_challenge") != challenge);
	}

	SECTION("Reject invalid callbacks without exchanging a code")
	{
		login.finishPixivLogin(QUrl("https://accounts.pixiv.net.example.org"), callback);
		REQUIRE(spy.size() == 1);
		REQUIRE(spy.takeFirst().first().value<Login::Result>() == Login::Failure);

		const QStringList invalid {
			"https://account/login?code=test", "pixiv://other/login?code=test",
			"pixiv://account/login/other?code=test", "pixiv://account/login?code=",
			"pixiv://account/login?code=one&code=two", "pixiv://account/login?error=denied&code=test"
		};
		for (const QString &target : invalid) {
			login.startPixivLogin();
			login.finishPixivLogin(origin, QUrl(target));
			REQUIRE(spy.size() == 1);
			REQUIRE(spy.takeFirst().first().value<Login::Result>() == Login::Failure);
		}
	}

	SECTION("A partial token response preserves the previous account")
	{
		CustomNetworkAccessManager::NextFiles.enqueue("tests/resources/oauth2/ok.json");
		login.finishPixivLogin(origin, callback);
		REQUIRE(spy.wait());
		REQUIRE(spy.takeFirst().first().value<Login::Result>() == Login::Failure);
		REQUIRE(settings->value("auth/accessToken").toString() == "old_access");
		REQUIRE(settings->value("auth/refreshToken").toString() == "old_refresh");
	}

	SECTION("Confirming the site settings keeps automatic token refresh running")
	{
		// Sign in with cached tokens, then recreate the login as the Confirm button does.
		settings->setValue("auth/accessTokenExpiration", QDateTime::currentDateTimeUtc().addSecs(2));
		site->syncSettings();
		site->loadConfig();
		site->login(true);
		REQUIRE(site->isLoggedIn());
		site->loadConfig();

		// No search or explicit login should be needed for either refresh.
		QSignalSpy loginSpy(site, &Site::loggedIn);
		QTemporaryFile response;
		REQUIRE(response.open());
		response.write(R"({"token_type":"bearer","access_token":"renewed","refresh_token":"rotated","expires_in":1})");
		response.close();
		CustomNetworkAccessManager::NextFiles.enqueue(response.fileName());
		CustomNetworkAccessManager::NextFiles.enqueue("tests/resources/oauth2/ok.json");
		const auto refreshed = [site]() {
			return site->setting("auth/accessToken").toString() == "test_token";
		};
		REQUIRE(QTest::qWaitFor(refreshed, 5000));
		REQUIRE(site->setting("auth/refreshToken").toString() == "rotated");
		REQUIRE(loginSpy.isEmpty());
		REQUIRE(site->isLoggedIn());
	}

	SECTION("The default login reuses the saved tokens without a second exchange")
	{
		QTemporaryFile response;
		REQUIRE(response.open());
		response.write(R"({"response":{"token_type":"bearer","access_token":"new_access","refresh_token":"new_refresh","expires_in":3600}})");
		response.close();
		CustomNetworkAccessManager::NextFiles.enqueue(response.fileName());
		login.finishPixivLogin(origin, callback);
		REQUIRE(spy.wait());
		REQUIRE(spy.takeFirst().first().value<Login::Result>() == Login::Success);
		REQUIRE(settings->value("auth/refreshToken").toString() == "new_refresh");
		REQUIRE(settings->value("auth/accessTokenExpiration").toDateTime() > QDateTime::currentDateTimeUtc());

		login.finishPixivLogin(origin, callback);
		REQUIRE(spy.size() == 1);
		REQUIRE(spy.takeFirst().first().value<Login::Result>() == Login::Failure);
		site->syncSettings();
		site->loadConfig();
		site->login(true);
		REQUIRE(site->isLoggedIn());
		const QNetworkRequest request = site->makeRequest(QUrl("https://app-api.pixiv.net/"));
		REQUIRE(request.rawHeader("Authorization") == "Bearer new_access");

		// Once the access token expires, the normal refresh flow must still work.
		site->setSetting("auth/accessTokenExpiration", QDateTime::currentDateTimeUtc().addSecs(-1), {});
		site->loadConfig();
		CustomNetworkAccessManager::NextFiles.enqueue("tests/resources/oauth2/ok.json");
		QSignalSpy refreshSpy(site, &Site::loggedIn);
		site->login(true);
		REQUIRE(refreshSpy.wait());
		REQUIRE(site->isLoggedIn());
		REQUIRE(site->setting("auth/accessToken").toString() == "test_token");
		REQUIRE(site->setting("auth/refreshToken").toString() == "new_refresh");
	}
}
