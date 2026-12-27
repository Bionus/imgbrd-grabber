#include "webview-window.h"
#include <QWebEngineCookieStore>
#include <QWebEngineNavigationRequest>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineSettings>
#include <utility>
#include <ui_webview-window.h>
#include "models/site.h"
#include "network/persistent-cookie-jar.h"


WebViewWindow::WebViewWindow(Site *site, QWidget *parent)
	: QDialog(parent), ui(new Ui::WebViewWindow), m_site(site)
{
	setAttribute(Qt::WA_DeleteOnClose);
	ui->setupUi(this);

	const QUrl url(m_site->fixUrl("/"));

	// Build web view
	auto *profile = new QWebEngineProfile(ui->webView);
	profile->setPersistentCookiesPolicy(QWebEngineProfile::NoPersistentCookies);
	profile->setHttpUserAgent(m_site->userAgent());
	auto *page = new QWebEnginePage(profile, ui->webView);
	page->load(url);
	ui->webView->setPage(page);

	// Set the web view's cookies based on the site's cookie jar
	QWebEngineCookieStore *cookieStore = profile->cookieStore();
	auto *cookieJar = m_site->cookieJar();
	for (const auto &cookie : cookieJar->getAllCookies()) {
		cookieStore->setCookie(cookie);
	}

	// Timer to de-bounce the saving of the cookies on disk
	m_saveCookies.setSingleShot(true);
	m_saveCookies.setInterval(1000);
	connect(&m_saveCookies, &QTimer::timeout, [=]() {
		cookieJar->save();
	});

	// Cookie listener to automatically sync the web view cookies with the site's cookie jar
	connect(cookieStore, &QWebEngineCookieStore::cookieRemoved, [=](const QNetworkCookie &cookie) {
		if (m_cookies.isEmpty()) {
			cookieJar->deleteCookie(cookie);
			m_saveCookies.start();
		}
	});
	connect(cookieStore, &QWebEngineCookieStore::cookieAdded, [=](const QNetworkCookie &cookie) {
		if (m_cookies.isEmpty() || m_cookies.contains(cookie.name())) {
			cookieJar->insertCookie(cookie);
			m_saveCookies.start();

			if (!m_cookies.isEmpty()) {
				emit cookieFound(cookie.name());
				close();
			}
		}
	});

	// Handle the signals from the basic UI
	connect(ui->lineUrl, &QLineEdit::returnPressed, [this, page]() {
		page->load(QUrl(ui->lineUrl->text()));
	});
	connect(ui->buttonGo, &QPushButton::clicked, [this, page]() {
		page->load(QUrl(ui->lineUrl->text()));
	});
	connect(page, &QWebEnginePage::urlChanged, [this](const QUrl &url) {
		ui->lineUrl->setText(url.toString());
	});
}

WebViewWindow::WebViewWindow(Site *site, QStringList cookies, QWidget *parent)
	: WebViewWindow(site, parent)
{
	m_cookies = std::move(cookies);
}

WebViewWindow::WebViewWindow(const QUrl &url, const QString &callbackScheme, const QString &acceptLanguage, QWidget *parent)
	: QDialog(parent), ui(new Ui::WebViewWindow), m_site(nullptr)
{
	setAttribute(Qt::WA_DeleteOnClose);
	ui->setupUi(this);
	ui->lineUrl->setReadOnly(true);
	ui->buttonGo->hide();

	// A new off-the-record profile uses the browser's own user agent, not the API client's.
	auto *profile = new QWebEngineProfile(this);
	profile->setHttpAcceptLanguage(acceptLanguage);
	auto *page = new QWebEnginePage(profile, ui->webView);
	ui->webView->setPage(page);
	connect(page, &QWebEnginePage::urlChanged, this, [this](const QUrl &current) {
		ui->lineUrl->setText(current.toString(QUrl::RemoveUserInfo | QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment));
	});

	// Scripted app redirects require this policy. Reject every non-HTTPS navigation
	// here so WebEngine never passes a code or another custom scheme to the OS.
	page->settings()->setUnknownUrlSchemePolicy(QWebEngineSettings::AllowAllUnknownUrlSchemes);
	connect(page, &QWebEnginePage::navigationRequested, this, [this, page, callbackScheme](QWebEngineNavigationRequest &request) {
		const QUrl target = request.url();
		if (target.scheme() == "https") {
			return;
		}
		request.reject();
		if (request.isMainFrame() && target.scheme() == callbackScheme) {
			ui->webView->setEnabled(false);
			ui->lineUrl->setText(tr("Signing in..."));
			emit authorizationCallback(page->url(), target);
		}
	});
	page->load(url);
}

WebViewWindow::~WebViewWindow()
{
	delete ui;

	// If we are still pending a "save cookies" operation, do it now
	if (m_saveCookies.isActive()) {
		m_saveCookies.stop();
		m_site->cookieJar()->save();
	}
}
