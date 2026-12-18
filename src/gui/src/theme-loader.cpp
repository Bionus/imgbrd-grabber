#include "theme-loader.h"
#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPalette>
#include <QPixmapCache>
#include <QRegularExpression>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <cmath>
#include <utility>


/**
 * Relative luminance of a color, as defined by the WCAG.
 */
static double luminance(const QColor &color)
{
	const auto linear = [](double channel) {
		return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
	};
	return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
}

/**
 * Path of the high DPI version of an image, that Qt loads by itself when it exists.
 */
static QString highDpiPath(const QString &path)
{
	const QFileInfo info(path);
	return info.path() + "/" + info.completeBaseName() + "@2x." + info.suffix();
}

/**
 * Save a copy of an image in the shade matching its color, if it has one of the reference colors.
 */
static bool tintImage(const QString &source, const QString &target, const QList<QColor> &references, const QList<QColor> &shades)
{
	QImage image = QImage(source).convertToFormat(QImage::Format_ARGB32);
	if (image.isNull()) {
		return false;
	}

	// Average color weighted by opacity, as the edges of the shapes are not exactly of the reference color
	qint64 red = 0;
	qint64 green = 0;
	qint64 blue = 0;
	qint64 opacity = 0;
	for (int y = 0; y < image.height(); ++y) {
		const auto *line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
		for (int x = 0; x < image.width(); ++x) {
			const int alpha = qAlpha(line[x]);
			red += qRed(line[x]) * alpha;
			green += qGreen(line[x]) * alpha;
			blue += qBlue(line[x]) * alpha;
			opacity += alpha;
		}
	}
	if (opacity == 0) {
		return false;
	}

	for (int i = 0; i < references.count(); ++i) {
		const QColor &reference = references[i];
		if (qAbs(red / opacity - reference.red()) > 8 || qAbs(green / opacity - reference.green()) > 8 || qAbs(blue / opacity - reference.blue()) > 8) {
			continue;
		}

		const QColor &shade = shades[i];
		for (int y = 0; y < image.height(); ++y) {
			auto *line = reinterpret_cast<QRgb*>(image.scanLine(y));
			for (int x = 0; x < image.width(); ++x) {
				line[x] = qRgba(shade.red(), shade.green(), shade.blue(), qAlpha(line[x]));
			}
		}

		return QDir().mkpath(QFileInfo(target).path()) && image.save(target);
	}

	return false;
}


ThemeLoader::ThemeLoader(QString path, QSettings *settings, QObject *parent)
	: QObject(parent), m_path(std::move(path)), m_settings(settings)
{
	connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, &ThemeLoader::themeFileChanged);

	// Used to know when the system accent color changes
	qApp->installEventFilter(this);
}

void ThemeLoader::migrateSettings(QSettings *settings)
{
	// The "QDarkStyleSheet" theme was renamed to "OldDark"
	if (settings->value("theme").toString() == QLatin1String("QDarkStyleSheet")) {
		settings->setValue("theme", "OldDark");
	}
}

/**
 * Shade of the accent color to use instead of a reference color of a theme.
 *
 * The shade has the hue of the accent color and the luminance of the reference, so that texts stay as readable as with
 * the reference. A grey accent gives a grey shade, and a muted accent a muted shade.
 *
 * @param	reference	The color of the theme to replace
 * @param	accent		The accent color
 * @param	emphasis	Make muted shades lighter (1) or darker (-1), as they can't stand out by their hue: up to twice the contrast with the reference for a grey accent, and no change for a colorful one
 * @return	The shade of the accent color
 */
QColor ThemeLoader::accentShade(const QColor &reference, const QColor &accent, int emphasis)
{
	const QColor hue = QColor::fromHsvF(qMax(0.0f, accent.hsvHueF()), 1, 1);
	const double colorfulness = qMin(1.0, 2.0 * accent.hslSaturationF());
	const double chroma = reference.valueF() * reference.hsvSaturationF() * colorfulness;
	const double target = qBound(0.0, (luminance(reference) + 0.05) * std::pow(2.0, emphasis * (1 - colorfulness)) - 0.05, 1.0);

	// Colors of this hue from black (0) to white (1 + chroma), with the wanted chroma in between
	const auto colorAt = [&](double position) {
		const double color = qMin(position, qMin(chroma, 1 + chroma - position));
		const double white = qMax(0.0, position - chroma);
		const auto channel = [&](float value) {
			return static_cast<float>(qMin(1.0, value * color + white));
		};
		return QColor::fromRgbF(channel(hue.redF()), channel(hue.greenF()), channel(hue.blueF()));
	};

	// The luminance increases with the position
	double low = 0;
	double high = 1 + chroma;
	for (int i = 0; i < 16; ++i) {
		const double middle = (low + high) / 2;
		if (luminance(colorAt(middle)) < target) {
			low = middle;
		} else {
			high = middle;
		}
	}
	return colorAt((low + high) / 2);
}

QStringList ThemeLoader::getAllThemes() const
{
	QStringList themes = QDir(m_path).entryList(QDir::Dirs | QDir::NoDotAndDotDot);

	// Always show built-in themes first, in a fixed order
	static const QStringList builtinThemes { "Default", "Light", "Dark", "OldDark" };
	for (auto it = builtinThemes.crbegin(); it != builtinThemes.crend(); ++it) {
		if (themes.removeOne(*it)) {
			themes.prepend(*it);
		}
	}

	return themes;
}


bool ThemeLoader::setTheme(const QString &name)
{
	QString defaultStyleSheet;

	#ifdef Q_OS_WIN
		if (m_settings->value("Interface/scaleFontSize", true).toBool()) {
			// Use a minimum font-size of 9pt for all elements on scaled screens
			double screenRatio = (qApp->primaryScreen()->logicalDotsPerInchX() * qApp->devicePixelRatio()) / 96.0;
			if (screenRatio > 1.0) {
				defaultStyleSheet = "* { font-size: 9pt; }";
			}
		}
	#endif

	const QString dir = QString(m_path).replace('\\', '/') + name + "/";
	const QString cssFile = dir + "style.css";

	QFile f(cssFile);
	if (!f.open(QFile::ReadOnly | QFile::Text)) {
		m_accent = QColor();
		m_styleSheet = defaultStyleSheet;
		qApp->setStyleSheet(m_styleSheet);
		return false;
	}

	QString css = f.readAll();
	f.close();

	// Replace urls relative paths by absolute ones
	css.replace("url(", "url(" + dir);

	// Use the system accent color in the themes supporting it
	css = applyAccent(css, dir, name);

	// Update watcher if necessary
	if (m_currentTheme != name) {
		m_currentTheme = name;

		if (!m_watcher.files().isEmpty()) {
			m_watcher.removePaths(m_watcher.files());
		}
		m_watcher.addPath(cssFile);
	}

	m_styleSheet = defaultStyleSheet + css;
	qApp->setStyleSheet(m_styleSheet);
	return true;
}

/**
 * Replace the accent colors of a theme by shades of the system accent color.
 *
 * A theme lists its accent colors in a comment of its stylesheet, from the closest to the background to the furthest:
 * "@accent-colors #26486B #346792 #1A72BB". They are replaced in the stylesheet and in the images having these colors.
 *
 * @param	css		The stylesheet of the theme, with absolute paths
 * @param	dir		The directory of the theme
 * @param	name	The name of the theme
 * @return	The stylesheet using the system accent color
 */
QString ThemeLoader::applyAccent(const QString &css, const QString &dir, const QString &name)
{
	static const QRegularExpression listRx("@accent-colors((?:\\s+#[0-9a-fA-F]{6})+)");
	static const QRegularExpression spaceRx("\\s+");
	static const QRegularExpression colorRx("#[0-9a-fA-F]{6}\\b");
	static const QRegularExpression borderRx("border[a-z-]*\\s*:");
	static const QRegularExpression urlRx("url\\(([^)]+)\\)");

	const QRegularExpressionMatch list = listRx.match(css);
	if (!list.hasMatch()) {
		m_accent = QColor();
		return css;
	}
	m_accent = qApp->palette().color(QPalette::Accent);

	// Fills keep the luminance of the theme for the text on them, while borders and images can be emphasized.
	// The emphasis goes away from the background, so towards the luminance of the last color.
	QList<QColor> references;
	for (const QString &color : list.captured(1).split(spaceRx, Qt::SkipEmptyParts)) {
		references.append(QColor(color));
	}
	const double direction = luminance(references.last()) - luminance(references.first());
	const int emphasis = direction > 0 ? 1 : (direction < 0 ? -1 : 0);
	QList<QColor> fills;
	QList<QColor> strokes;
	for (const QColor &reference : std::as_const(references)) {
		fills.append(accentShade(reference, m_accent));
		strokes.append(accentShade(reference, m_accent, emphasis));
	}

	// Replace the colors in the stylesheet
	QString result;
	qsizetype end = 0;
	QRegularExpressionMatchIterator colors = colorRx.globalMatch(css);
	while (colors.hasNext()) {
		const QRegularExpressionMatch color = colors.next();
		const qsizetype index = references.indexOf(QColor(color.captured()));
		if (index < 0) {
			continue;
		}

		// The property is at the start of the declaration the color is in
		qsizetype start = color.capturedStart();
		while (start > 0 && css[start - 1] != ';' && css[start - 1] != '{' && css[start - 1] != '}') {
			--start;
		}
		const bool border = css.mid(start, color.capturedStart() - start).contains(borderRx);

		result += css.mid(end, color.capturedStart() - end) + (border ? strokes : fills)[index].name();
		end = color.capturedEnd();
	}
	result += css.mid(end);

	// Replace the images, by tinted copies as the theme directory may be read-only
	const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/themes/" + name + "/";
	QSet<QString> images;
	QRegularExpressionMatchIterator urls = urlRx.globalMatch(result);
	while (urls.hasNext()) {
		images.insert(urls.next().captured(1));
	}
	bool tinted = false;
	for (const QString &image : std::as_const(images)) {
		const QString relative = image.mid(dir.length());
		if (relative.contains("..") || !tintImage(image, cache + relative, references, strokes)) {
			continue;
		}
		tintImage(highDpiPath(image), highDpiPath(cache + relative), references, strokes);
		result.replace("url(" + image + ")", "url(" + cache + relative + ")");
		tinted = true;
	}

	// Qt caches images by path and modification time, with a precision of a second only
	if (tinted) {
		QPixmapCache::clear();
	}

	return result;
}

bool ThemeLoader::eventFilter(QObject *watched, QEvent *event)
{
	// Reload the theme when the system accent color changes, if another loader did not change the theme since
	if (watched == qApp && event->type() == QEvent::ApplicationPaletteChange) {
		if (m_accent.isValid() && m_accent != qApp->palette().color(QPalette::Accent) && qApp->styleSheet() == m_styleSheet) {
			setTheme(m_currentTheme);
		}
	}

	return QObject::eventFilter(watched, event);
}

void ThemeLoader::themeFileChanged()
{
	setTheme(m_currentTheme);
}
