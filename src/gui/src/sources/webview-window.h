#ifndef WEBVIEW_WINDOW_H
#define WEBVIEW_WINDOW_H

#include <QDialog>
#include <QPointer>
#include <QTimer>
#include <QUrl>


namespace Ui
{
	class WebViewWindow;
}


class QWidget;
class Site;

class WebViewWindow : public QDialog
{
	Q_OBJECT

	public:
		/**
		 * Load the site's homepage or a verification page in a web view.
		 * Will also update the cookies so that they can be used in future "raw" API requests.
		 *
		 * @param site The site to try to load
		 * @param parent The parent widget
		 * @param challengeUrl Sanitized URL for a pending verification, or empty for browsing
		 */
		explicit WebViewWindow(Site *site, QWidget *parent = nullptr, const QUrl &challengeUrl = {});

		/**
		 * A special constructor that will cause the window to close once any of the given cookies is saved.
		 *
		 * @param site The site to try to load
		 * @param cookies The list of cookies to wait for in the web view
		 * @param parent The parent widget
		 */
		explicit WebViewWindow(Site *site, QStringList cookies, QWidget *parent = nullptr);

		/**
		 * Destroys this window.
		 */
		~WebViewWindow() override;

	signals:
		/**
		 * Emitted once a cookie passed to the constructor is saved.
		 *
		 * @param cookieName The name of the cookie that was found
		 */
		void cookieFound(const QString &cookieName);

	private:
		void setupChallenge(const QUrl &url);
		Ui::WebViewWindow *ui;
		QPointer<Site> m_site;
		bool m_sawChallenge = false;
		QTimer m_saveCookies;
		QStringList m_cookies;
};

#endif // WEBVIEW_WINDOW_H
