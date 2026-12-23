#ifndef THEME_LOADER_H
#define THEME_LOADER_H

#include <QColor>
#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QStringList>


class QEvent;
class QSettings;

class ThemeLoader : public QObject
{
	Q_OBJECT

	public:
		explicit ThemeLoader(QString path, QSettings *settings, QObject *parent = nullptr);
		static void migrateSettings(QSettings *settings);
		static QColor accentShade(const QColor &reference, const QColor &accent, int emphasis = 0);
		QStringList getAllThemes() const;
		bool setTheme(const QString &name);
		bool eventFilter(QObject *watched, QEvent *event) override;

	protected slots:
		void themeFileChanged();

	private:
		QString applyAccent(const QString &css, const QString &dir, const QString &name);

	private:
		QString m_path;
		QSettings *m_settings;
		QString m_currentTheme;
		QString m_styleSheet;
		QColor m_accent;
		QFileSystemWatcher m_watcher;
};

#endif // THEME_LOADER_H
