#include <QCheckBox>
#include <QDesktopServices>
#include <QDir>
#include <QPlainTextEdit>
#include <QScopeGuard>
#include <QScopedPointer>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QUrl>
#include "catch.h"
#include "logger.h"
#include "main-window.h"
#include "models/profile.h"
#include "settings/options-window.h"
#include "source-helpers.h"
#include "tabs/log-tab.h"


TEST_CASE("Saving the log limit updates the running window")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");
	const QScopedPointer<Profile> profile(makeProfile());
	REQUIRE_FALSE(profile->getSites().isEmpty());
	QSettings *settings = profile->getSettings();
	settings->setValue("start", "none");
	settings->setValue("Log/shownEntries", 12);
	MainWindow window(profile.data());
	window.init({}, {});
	auto *tab = window.findChild<LogTab*>();
	REQUIRE(tab != nullptr);
	const auto *log = tab->findChild<QPlainTextEdit*>("labelLog");
	REQUIRE(log != nullptr);
	REQUIRE(log->maximumBlockCount() == 12);

	OptionsWindow options(profile.data(), &window);
	auto *show = options.findChild<QCheckBox*>("checkShowLog");
	auto *limit = options.findChild<QSpinBox*>("spinLogShownEntries");
	REQUIRE(show != nullptr);
	REQUIRE(limit != nullptr);
	REQUIRE(limit->value() == 12);
	show->setChecked(false);
	REQUIRE_FALSE(limit->isEnabled());
	show->setChecked(true);
	REQUIRE(limit->isEnabled());
	limit->setValue(3);
	options.save();
	window.optionsClosed();
	REQUIRE(settings->value("Log/shownEntries").toInt() == 3);
	REQUIRE(log->maximumBlockCount() == 3);
}


class LogUrlRecorder : public QObject
{
	Q_OBJECT

	public:
		QList<QUrl> urls;

	public slots:
		void record(const QUrl &url)
		{
			urls.append(url);
		}
};


TEST_CASE("Log actions open the local file and its directory")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QString previous = QDir::currentPath();
	const auto restorePath = qScopeGuard([previous]() { QDir::setCurrent(previous); });
	REQUIRE(QDir::setCurrent(dir.path()));
	REQUIRE(QDir().mkpath("tests/resources"));
	auto &logger = Logger::getInstance();
	logger.initialize();
	const auto closeLog = qScopeGuard([&logger]() { logger.logToConsole(); });
	logger.setLogFile(QDir(logger.logDirectory()).filePath("test log #1.log"));
	LogUrlRecorder recorder;
	QDesktopServices::setUrlHandler("file", &recorder, "record");
	const auto restore = qScopeGuard([]() { QDesktopServices::unsetUrlHandler("file"); });

	QSettings settings(dir.filePath("settings.ini"), QSettings::IniFormat);
	LogTab tab(&settings);
	tab.open();
	tab.openDir();
	REQUIRE(recorder.urls.size() == 2);
	REQUIRE(recorder.urls.at(0) == QUrl::fromLocalFile(logger.logFile()));
	REQUIRE(recorder.urls.at(1) == QUrl::fromLocalFile(logger.logDirectory()));
}

#include "log-settings-test.moc"
