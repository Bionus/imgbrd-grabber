#ifndef LOG_TAB_H
#define LOG_TAB_H

#include <QWidget>


namespace Ui
{
	class LogTab;
}


class QSettings;

class LogTab : public QWidget
{
	Q_OBJECT

	public:
		explicit LogTab(const QSettings *settings, QWidget *parent = nullptr);
		~LogTab() override;

		static int shownEntries(const QSettings *settings);
		void applySettings(const QSettings *settings);

	public slots:
		void write(const QString &msg);
		void clear();
		void open();
		void openDir();

	protected:
		void changeEvent(QEvent *event) override;

	private:
		Ui::LogTab *ui;
};

#endif // LOG_TAB_H
