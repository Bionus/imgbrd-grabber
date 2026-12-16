#include "models/sidecar-repair.h"
#include <QDir>
#include <QFileInfo>
#include <QMap>
#include <QSet>
#include <QSettings>
#include "external/exiftool.h"
#include "logger.h"
#include "models/image.h"
#include "models/metadata-database/metadata-database.h"
#include "models/profile.h"
#include "tags/tag.h"


// Work on a snapshot so the scanner never accesses the profile's database connections.
void findMissingSidecars(QPromise<QList<MissingSidecar>> &promise, const QMultiHash<QString, QString> &files, const QString &folder, const QStringList &extensions, bool omitExtension)
{
	const QFileInfo root(folder);
	if (!root.isDir() || !root.isReadable()) {
		return;
	}

	QString prefix = QDir(folder).absolutePath();
	if (!prefix.endsWith('/')) {
		prefix += '/';
	}
	#ifdef Q_OS_WIN
		const auto sensitivity = Qt::CaseInsensitive;
	#else
		const auto sensitivity = Qt::CaseSensitive;
	#endif

	QMap<QString, MissingSidecar> candidates;
	for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
		if (promise.isCanceled()) {
			return;
		}
		const QFileInfo file(it.value());
		const QString path = QDir::cleanPath(file.absoluteFilePath());
		if (!path.startsWith(prefix, sensitivity) || file.suffix().compare("xmp", Qt::CaseInsensitive) == 0
			|| (!extensions.isEmpty() && !extensions.contains(file.suffix()))) {
			continue;
		}

		// Different media can share one sidecar name when the extension is omitted.
		const QString sidecar = QDir::fromNativeSeparators(Exiftool::sidecarPath(path, omitExtension));
		auto found = candidates.find(sidecar);
		if (found == candidates.end()) {
			candidates.insert(sidecar, { path, it.key() });
		} else if (found->md5 != it.key()) {
			found->md5.clear();
		}
	}

	// List each folder once to avoid a network round trip per existing sidecar.
	QString directory;
	QSet<QString> sidecars;
	QList<MissingSidecar> missing;
	int current = 0;
	promise.setProgressRange(0, candidates.size());
	for (auto it = candidates.constBegin(); it != candidates.constEnd(); ++it) {
		if (promise.isCanceled()) {
			return;
		}
		promise.setProgressValue(++current);
		const QFileInfo sidecar(it.key());
		if (directory != sidecar.path()) {
			directory = sidecar.path();
			const QStringList names = QDir(directory).entryList({ "*.xmp" }, QDir::Files | QDir::Hidden, QDir::NoSort);
			sidecars = QSet<QString>(names.begin(), names.end());
		}
		if (!sidecars.contains(sidecar.fileName()) && !sidecar.exists() && QFileInfo(it->path).isFile()) {
			missing.append(it.value());
		}
	}
	promise.addResult(missing);
}

MissingSidecar::Result MissingSidecar::repair(Profile *profile) const
{
	MetadataDatabase *database = profile->metadataDatabase();
	if (md5.isEmpty() || !database || !profile->getSettings()->value("Save/MetadataDatabase", false).toBool()) {
		return Result::Skipped;
	}

	// Use a configured source for single-post tokens. The merged tokens also
	// include records from sources that are no longer in the profile.
	const auto entries = database->get(md5);
	for (const MetadataDatabaseEntry &entry : entries) {
		Site *site = profile->getSites().value(entry.website);
		if (!site) {
			continue;
		}
		QMap<QString, QString> types;
		for (auto it = entry.tags.constBegin(); it != entry.tags.constEnd(); ++it) {
			for (const QString &tag : it.value()) {
				types.insert(tag, it.key());
			}
		}
		QList<Tag> tags;
		for (const QString &tag : entry.allTags) {
			tags.append(Tag(tag, types.value(tag, "unknown")));
		}

		const QFileInfo file(path);
		const QMap<QString, QString> details {
			{ "md5", md5 }, { "id", entry.id }, { "ext", file.suffix() }
		};
		QVariantMap data { { "rating", entry.rating } };
		if (entry.date.isValid()) {
			data.insert("date", entry.date);
		}
		Image image(site, details, {}, data, profile);
		image.setTags(tags);
		const QString sidecar = image.onlySidecarPath(path);
		if (sidecar.isEmpty() || QFileInfo::exists(sidecar) || !file.isFile()) {
			return Result::Skipped;
		}
		if (!image.updateMetadata(path, true, true)) {
			log(QStringLiteral("Could not repair the missing sidecar file of `%1`").arg(path), Logger::Warning);
			return Result::Failed;
		}
		log(QStringLiteral("Repaired missing sidecar file `%1`").arg(sidecar), Logger::Info);
		return Result::Repaired;
	}
	return Result::Skipped;
}
