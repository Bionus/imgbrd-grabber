#if !defined(HEADLESS)

#include <QCheckBox>
#include <QFile>
#include <QPointer>
#include <QTemporaryDir>
#include "models/javascript-source-engine.h"
#include "models/profile.h"
#include "models/site.h"
#include "sources/sources-settings-window.h"
#include "catch.h"

#if defined(USE_WEBENGINE)
	#include <QNetworkCookie>
	#include <QScopeGuard>
	#include <QSignalSpy>
	#include <QTcpServer>
	#include <QTcpSocket>
	#include <QWebEngineView>
	#include "logger.h"
	#include "network/persistent-cookie-jar.h"
	#include "sources/webview-window.h"
#endif


static void writeModel(const QTemporaryDir &dir)
{
	QFile model(dir.filePath("model.js"));
	REQUIRE(model.open(QFile::WriteOnly));
	model.write("export var source = { name: 'Local', apis: { xml: {} } };");
}

TEST_CASE("Website challenge settings")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	writeModel(dir);
	Profile profile(dir.path());
	JavaScriptSourceEngine engine(dir.filePath("model.js"), dir.filePath("helper.js"));
	Site site("example.org", &engine, dir.path(), &profile);
	auto *options = new SourcesSettingsWindow(&profile, &site);
	auto *check = options->findChild<QCheckBox*>("checkChallengeDetection");
	REQUIRE(check != nullptr);
	REQUIRE_FALSE(check->isChecked());
	#if defined(USE_WEBENGINE)
		REQUIRE(check->isEnabled());
		check->setChecked(true);
		options->save();
		SourcesSettingsWindow reopened(&profile, &site);
		REQUIRE(reopened.findChild<QCheckBox*>("checkChallengeDetection")->isChecked());
	#else
		REQUIRE_FALSE(check->isEnabled());
		delete options;
	#endif
}

#if defined(USE_WEBENGINE)
TEST_CASE("Verification WebView waits for a new clearance cookie or a successful navigation", "[.][webengine]")
{
	QTcpServer server;
	REQUIRE(server.listen(QHostAddress::LocalHost));
	const QString host = "127.0.0.1:" + QString::number(server.serverPort());
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	writeModel(dir);
	Profile profile(dir.path());
	JavaScriptSourceEngine engine(dir.filePath("model.js"), dir.filePath("helper.js"));
	Site site(host, &engine, dir.path(), &profile);
	const QUrl url(site.baseUrl());
	REQUIRE(site.cookieJar()->setCookiesFromUrl({ QNetworkCookie("cf_clearance", "old") }, url));
	QByteArray initialRequest;
	bool routeCleared = false;
	QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
		QTcpSocket *socket = server.nextPendingConnection();
		QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, &initialRequest, &routeCleared]() {
			if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n")) {
				return;
			}
			const auto request = socket->readAll();
			socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\n");
			if (request.startsWith("GET /posts.xml ")) {
				initialRequest = request;
			}
			const bool verified = request.startsWith("GET /verified ");
			if (verified) {
				socket->write("Set-Cookie: cf_clearance=new; Path=/\r\n");
			}
			// Keep the challenge visible in the cookie case so navigation can't pass it.
			if (verified || (!routeCleared && request.startsWith("GET /posts.xml "))) {
				socket->write("\r\n<html><title>Local | Verification</title><div id='challenge-prompt'>"
							  "<input id='challenge-checkbox'></div>"
							  "<script>console.warn('test warning'); console.error('test error');</script></html>");
			} else {
				socket->write("\r\n<html>OK</html>");
			}
			socket->disconnectFromHost();
		});
	});

	const bool withCookie = GENERATE(true, false);
	const QUrl route = url.resolved(QUrl("/posts.xml"));
	QWidget parent;
	parent.setAttribute(Qt::WA_DontShowOnScreen);
	parent.show();
	const WId parentId = parent.winId();
	auto &logger = Logger::getInstance();
	const auto restore = qScopeGuard([&logger] { logger.setLogLevel(Logger::Info); });
	logger.setLogLevel(Logger::Debug);
	QSignalSpy logs(&logger, &Logger::newLog);
	QPointer<WebViewWindow> window = new WebViewWindow(&site, &parent, route);
	window->setAttribute(Qt::WA_DontShowOnScreen);
	auto *view = window->findChild<QWebEngineView*>();
	QSignalSpy loaded(view, &QWebEngineView::loadFinished);
	QSignalSpy finished(window, &QDialog::finished);
	window->show();
	REQUIRE(loaded.wait(10000));
	REQUIRE(loaded.last().first().toBool());
	CHECK(parent.winId() == parentId);
	QString messages;
	for (const auto &entry : logs) {
		messages += entry.first().toString() + '\n';
	}
	CHECK(messages.contains("[Debug] [Qt][js] test warning"));
	CHECK(messages.contains("[Debug] [Qt][js] test error"));
	REQUIRE(initialRequest.contains("cf_clearance=old"));
	REQUIRE_FALSE(finished.wait(200));
	if (withCookie) {
		view->load(url.resolved(QUrl("/verified")));
	} else {
		view->load(url.resolved(QUrl("/help")));
		REQUIRE(loaded.wait(10000));
		REQUIRE(loaded.last().first().toBool());
		REQUIRE_FALSE(finished.wait(200));
		REQUIRE(finished.isEmpty());
		routeCleared = true;
		view->load(route);
	}
	REQUIRE(finished.wait(10000));
	REQUIRE(finished.first().first().toInt() == QDialog::Accepted);
	if (withCookie) {
		REQUIRE_FALSE(site.cookieJar()->cookiesForUrl(url).isEmpty());
		REQUIRE(site.cookieJar()->cookiesForUrl(url).first().value() == "new");
		REQUIRE(site.cookieJar()->cookiesForUrl(url).first().domain() == url.host());
	}
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	REQUIRE(window.isNull());
}
#endif

#endif
