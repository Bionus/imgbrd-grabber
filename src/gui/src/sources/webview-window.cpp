#include "webview-window.h"
#include <QWebEngineCookieStore>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <utility>
#include <ui_webview-window.h>
#include "functions.h"
#include "logger.h"
#include "models/profile.h"
#include "models/site.h"
#include "network/persistent-cookie-jar.h"


namespace
{
	class ChallengePage final : public QWebEnginePage
	{
		public:
			using QWebEnginePage::QWebEnginePage;

		protected:
			void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel, const QString &message, int, const QString &) override
			{
				log(QStringLiteral("[Qt][js] ") + message, Logger::Debug);
			}
	};
}


WebViewWindow::WebViewWindow(Site *site, QWidget *parent, const QUrl &challengeUrl)
	: QDialog(parent), ui(new Ui::WebViewWindow), m_site(site)
{
	setAttribute(Qt::WA_DeleteOnClose);
	const bool challenge = !challengeUrl.isEmpty();
	if (challenge) {
		// Give WebEngine its own native window before it switches to accelerated
		// rendering, or Qt can recreate the already visible main window.
		create();
	}
	ui->setupUi(this);

	const QUrl url = challenge ? challengeUrl : m_site->fixUrl("/");
	connect(site, &QObject::destroyed, this, &QDialog::reject);

	// Build web view
	auto *profile = new QWebEngineProfile(this);
	profile->setPersistentCookiesPolicy(QWebEngineProfile::NoPersistentCookies);
	profile->setHttpUserAgent(m_site->userAgent());
	auto *page = challenge ? new ChallengePage(profile, ui->webView) : new QWebEnginePage(profile, ui->webView);
	ui->webView->setPage(page);

	// Set the web view's cookies based on the site's cookie jar
	QWebEngineCookieStore *cookieStore = profile->cookieStore();
	auto *cookieJar = m_site->cookieJar();
	const auto cookies = challenge ? cookieJar->cookiesForUrl(url) : cookieJar->getAllCookies();

	// Timer to de-bounce the saving of the cookies on disk
	m_saveCookies.setSingleShot(true);
	m_saveCookies.setInterval(1000);
	connect(&m_saveCookies, &QTimer::timeout, cookieJar, &PersistentCookieJar::save);

	// Cookie listener to automatically sync the web view cookies with the site's cookie jar
	connect(cookieStore, &QWebEngineCookieStore::cookieRemoved, this, [this](const QNetworkCookie &cookie) {
		if (m_site && m_cookies.isEmpty()) {
			m_site->cookieJar()->deleteCookie(cookie);
			m_saveCookies.start();
		}
	});
	connect(cookieStore, &QWebEngineCookieStore::cookieAdded, this, [this, challenge, pending = cookies, url](QNetworkCookie cookie) mutable {
		if (!m_site) {
			return;
		}
		if (challenge) {
			// Skip each import only once. A later refresh can reuse the same value.
			for (qsizetype i = 0; i < pending.size(); ++i) {
				const auto &original = pending.at(i);
				if (cookie.hasSameIdentifier(original) && cookie.value() == original.value()) {
					pending.removeAt(i);
					return;
				}
			}
			// Preserve host-only scope when normalizing cookies back into Qt's jar too.
			if (!cookie.domain().startsWith('.')) {
				if (cookie.domain() != url.host()) {
					return;
				}
				cookie.setDomain({});
			}
			if (m_site->cookieJar()->setCookiesFromUrl({ cookie }, url)) {
				m_saveCookies.start();
				if (cookie.name() == "cf_clearance" && !cookie.value().isEmpty()) {
					accept();
				}
			}
			return;
		}
		if (m_cookies.isEmpty() || m_cookies.contains(cookie.name())) {
			m_site->cookieJar()->insertCookie(cookie);
			m_saveCookies.start();

			if (!m_cookies.isEmpty()) {
				emit cookieFound(cookie.name());
				close();
			}
		}
	});

	for (auto cookie : cookies) {
		if (challenge && !cookie.domain().startsWith('.')) {
			// WebEngine interprets any explicit domain as including subdomains.
			cookie.setDomain({});
			cookieStore->setCookie(cookie, url);
		} else {
			cookieStore->setCookie(cookie);
		}
	}

	if (challenge) {
		setupChallenge(url);
	} else {
		connect(ui->lineUrl, &QLineEdit::returnPressed, this, [this, page]() {
			page->load(QUrl(ui->lineUrl->text()));
		});
		connect(ui->buttonGo, &QPushButton::clicked, this, [this, page]() {
			page->load(QUrl(ui->lineUrl->text()));
		});
	}
	connect(page, &QWebEnginePage::urlChanged, this, [this](const QUrl &url) {
		ui->lineUrl->setText(url.toString());
	});
	page->load(url);
}

void WebViewWindow::setupChallenge(const QUrl &url)
{
	setWindowTitle(tr("Website verification — %1").arg(url.host()));
	resize(620, 550);
	ui->lineUrl->setReadOnly(true);
	ui->buttonGo->setText(tr("Retry"));
	ui->buttonGo->setAutoDefault(false);
	connect(ui->buttonGo, &QPushButton::clicked, this, &QDialog::accept);
	connect(this, &QDialog::finished, m_site, [site = m_site](int result) {
		if (site) {
			site->finishWebChallenge(result == QDialog::Accepted);
		}
	});
	connect(m_site->getProfile(), &Profile::siteDeleted, this, [this](Site *site) {
		if (site == m_site) {
			reject();
		}
	});

	// A link to help or another page on the same host is not proof that the
	// protected route is accessible. Retry remains available after redirects.
	const QPointer<QWebEnginePage> page = ui->webView->page();
	connect(page, &QWebEnginePage::loadFinished, this, [this, page, url](bool ok) {
		if (!ok || page->url().host() != url.host()) {
			return;
		}
		page->toHtml([window = QPointer<WebViewWindow>(this), page, url, loadedUrl = page->url()](const QString &html) {
			if (!window || !page || html.isEmpty() || page->url() != loadedUrl) {
				return;
			}
			if (isChallengePage(html.left(16384).toUtf8())) {
				window->m_sawChallenge = true;
			} else if (window->m_sawChallenge && loadedUrl.matches(url, QUrl::RemoveFragment)) {
				window->accept();
			}
		});
	});
	QTimer::singleShot(5 * 60 * 1000, this, &QDialog::reject);
}

WebViewWindow::WebViewWindow(Site *site, QStringList cookies, QWidget *parent)
	: WebViewWindow(site, parent)
{
	m_cookies = std::move(cookies);
}

WebViewWindow::~WebViewWindow()
{
	delete ui;

	// If we are still pending a "save cookies" operation, do it now
	if (m_site && m_saveCookies.isActive()) {
		m_saveCookies.stop();
		m_site->cookieJar()->save();
	}
}
