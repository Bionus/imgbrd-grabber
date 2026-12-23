#include "tabs/log-tab.h"
#include <QDesktopServices>
#include <QFile>
#include <QScrollBar>
#include <QSettings>
#include <QUrl>
#include <ui_log-tab.h>
#include "logger.h"
#include "utils/logging.h"


LogTab::LogTab(const QSettings *settings, QWidget *parent)
	: QWidget(parent), ui(new Ui::LogTab)
{
	ui->setupUi(this);
	applySettings(settings);

	// Load already written log
	QFile logFile(Logger::getInstance().logFile());
	if (logFile.open(QFile::ReadOnly | QFile::Text)) {
		while (!logFile.atEnd()) {
			write(logFile.readLine());
		}
		logFile.close();
	}

	connect(&Logger::getInstance(), &Logger::newLog, this, &LogTab::write);
}

LogTab::~LogTab()
{
	close();
	delete ui;
}

int LogTab::shownEntries(const QSettings *settings)
{
	constexpr int defaultLimit = 5000;
	bool ok;
	const int limit = settings->value("Log/shownEntries").toInt(&ok);
	return ok && limit >= 0 ? limit : defaultLimit;
}

void LogTab::applySettings(const QSettings *settings)
{
	ui->labelLog->setMaximumBlockCount(shownEntries(settings));
}

void LogTab::write(const QString &msg)
{
	ui->labelLog->appendHtml(logToHtml(msg));
	ui->labelLog->verticalScrollBar()->setValue(ui->labelLog->verticalScrollBar()->maximum());
}

void LogTab::clear()
{
	ui->labelLog->clear();
}

void LogTab::open()
{
	QDesktopServices::openUrl(QUrl::fromLocalFile(Logger::getInstance().logFile()));
}

void LogTab::openDir()
{
	QDesktopServices::openUrl(QUrl::fromLocalFile(Logger::getInstance().logDirectory()));
}

void LogTab::changeEvent(QEvent *event)
{
	// Automatically re-translate this tab on language change
	if (event->type() == QEvent::LanguageChange) {
		ui->retranslateUi(this);
	}

	QWidget::changeEvent(event);
}
