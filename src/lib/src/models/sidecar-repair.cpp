#include "models/sidecar-repair.h"
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QSettings>
#include "external/exiftool.h"
#include "logger.h"
#include "models/image.h"
#include "models/metadata-database/metadata-database.h"
#include "models/profile.h"
#include "tags/tag.h"


static const QStringList mediaExtensions {
	"jpg", "jpeg", "png", "gif", "webp", "apng", "avif", "jxl", "bmp", "tif", "tiff", "heic", "heif",
	"mp4", "webm", "mkv", "mov", "m4v", "avi", "wmv", "flv", "ogv", "swf"
};

// An unregistered file can also use the same XMP name. Check the directory
// just before updating an existing file or creating a missing sidecar.
bool hasSharedSidecar(const QString &path, const QStringList &extensions)
{
	const QFileInfo file(path);
	const QString base = file.completeBaseName();
	if (!extensions.isEmpty()) {
		// Avoid listing an entire directory on every update, especially on network shares.
		const auto siblingExists = [&](const QString &ext) {
			return ext.compare("xmp", Qt::CaseInsensitive) != 0 && ext.compare(file.suffix(), SidecarCaseSensitivity) != 0
				&& QFileInfo(file.dir().filePath(base + "." + ext)).isFile();
		};
		for (const QString &ext : extensions) {
			if (siblingExists(ext)) {
				return true;
			}
		}

		// An existing XMP may belong to a format that was enabled in the past.
		// Text logs and retained ZIPs only count if explicitly enabled above.
		if (QFileInfo::exists(Exiftool::sidecarPath(path, true))) {
			for (const QString &ext : mediaExtensions) {
				if (!extensions.contains(ext, SidecarCaseSensitivity) && siblingExists(ext)) {
					return true;
				}
			}
		}
		return false;
	}

	QDirIterator siblings(file.path(), QDir::Files | QDir::Hidden);
	while (siblings.hasNext()) {
		siblings.next();
		const QString name = siblings.fileName();
		if (name.lastIndexOf('.') != base.size() || !name.startsWith(base, SidecarCaseSensitivity)) {
			continue;
		}
		const QString ext = name.mid(base.size() + 1);
		if (name.compare(file.fileName(), SidecarCaseSensitivity) != 0
			&& ext.compare("xmp", Qt::CaseInsensitive) != 0 && ext.compare("xmp_original", Qt::CaseInsensitive) != 0) {
			return true;
		}
	}
	return false;
}

bool needsSidecarRepair(const QFileInfo &sidecar, bool updateExisting)
{
	return !sidecar.isSymbolicLink() && (!sidecar.exists() || (sidecar.isFile() && (updateExisting || sidecar.size() == 0)));
}

static QString sidecarKey(const QString &name)
{
	return SidecarCaseSensitivity == Qt::CaseInsensitive ? name.toCaseFolded() : name;
}

// Work on a snapshot so the scanner never accesses the profile's database connections.
void findSidecarsToRepair(QPromise<QList<SidecarRepair>> &promise, const QMultiHash<QString, QString> &files, const QString &folder, const QStringList &extensions, bool omitExtension, bool updateExisting)
{
	const QFileInfo root(folder);
	if (!root.isDir() || !root.isReadable()) {
		return;
	}

	QString prefix = QDir::cleanPath(QDir(folder).absolutePath());
	if (!prefix.endsWith('/')) {
		prefix += '/';
	}
	#ifdef Q_OS_WIN
		const auto sensitivity = Qt::CaseInsensitive;
	#else
		const auto sensitivity = Qt::CaseSensitive;
	#endif

	QMap<QString, SidecarRepair> candidates;
	for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
		if (promise.isCanceled()) {
			return;
		}
		const QFileInfo file(it.value());
		const QString path = QDir::cleanPath(file.absoluteFilePath());
		if (!path.startsWith(prefix, sensitivity) || file.suffix().compare("xmp", Qt::CaseInsensitive) == 0
			|| (!extensions.isEmpty() && !extensions.contains(file.suffix(), SidecarCaseSensitivity))) {
			continue;
		}

		// Different media can share one sidecar name when the extension is omitted.
		const QString sidecar = QDir::fromNativeSeparators(Exiftool::sidecarPath(path, omitExtension));
		const QString key = sidecarKey(sidecar);
		auto found = candidates.find(key);
		if (found == candidates.end()) {
			candidates.insert(key, { path, it.key(), updateExisting, {} });
		} else if (!QFileInfo(found->path).isFile()) {
			*found = { path, it.key(), updateExisting, {} };
		} else if (found->md5 != it.key() && QFileInfo(path).isFile()) {
			found->md5.clear();
		}
	}

	checkSidecarCandidates(promise, candidates, omitExtension, extensions);
}

void checkSidecarCandidates(QPromise<QList<SidecarRepair>> &promise, const QMap<QString, SidecarRepair> &candidates, bool omitExtension, const QStringList &extensions)
{
	// Count both possible names per media file, including unregistered siblings.
	// For example, photo.jpg.xmp can belong to photo.jpg or photo.jpg.png.
	QString directory;
	QSet<QString> populated;
	QHash<QString, int> owners;
	QList<SidecarRepair> repairs;
	int current = 0;
	promise.setProgressRange(0, candidates.size());
	for (auto it = candidates.constBegin(); it != candidates.constEnd(); ++it) {
		if (promise.isCanceled()) {
			return;
		}
		promise.setProgressValue(++current);
		const QFileInfo sidecar(Exiftool::sidecarPath(it->path, omitExtension));
		if (directory != sidecar.path()) {
			directory = sidecar.path();
			populated.clear();
			owners.clear();
			QDirIterator entries(directory, QDir::Files | QDir::Hidden);
			while (!promise.isCanceled() && entries.hasNext()) {
				const QFileInfo entry = entries.nextFileInfo();
				const QString ext = entry.suffix();
				if (ext.compare("xmp", Qt::CaseInsensitive) == 0) {
					if (entry.size() > 0) {
						populated.insert(sidecarKey(entry.fileName()));
					}
					continue;
				}
				const bool unfiltered = extensions.isEmpty() && ext.compare("xmp_original", Qt::CaseInsensitive) != 0;
				if (unfiltered || extensions.contains(ext, SidecarCaseSensitivity) || mediaExtensions.contains(ext, Qt::CaseInsensitive)) {
					++owners[sidecarKey(entry.fileName())];
					if (entry.completeBaseName() != entry.fileName()) {
						++owners[sidecarKey(entry.completeBaseName())];
					}
				}
			}
		}
		if ((!it->updateExisting && populated.contains(sidecarKey(sidecar.fileName())))
			|| !needsSidecarRepair(sidecar, it->updateExisting) || !QFileInfo(it->path).isFile()) {
			continue;
		}

		SidecarRepair repair = it.value();
		if (owners.value(sidecarKey(sidecar.completeBaseName())) != 1) {
			repair.md5.clear();
		} else if (!repair.md5.isEmpty() && !sidecar.exists()) {
			const QFileInfo alternate(Exiftool::sidecarPath(it->path, !omitExtension));
			if (alternate.isSymbolicLink() || (alternate.isFile() && owners.value(sidecarKey(alternate.completeBaseName())) != 1)) {
				repair.md5.clear();
			} else if (alternate.isFile()) {
				repair.renameFrom = alternate.filePath();
			}
		}
		repairs.append(repair);
	}
	promise.addResult(repairs);
}

SidecarRepair::Result SidecarRepair::repair(Profile *profile) const
{
	MetadataDatabase *database = profile->metadataDatabase();
	QSettings *settings = profile->getSettings();
	if (md5.isEmpty() || !database || !settings->value("Save/MetadataDatabase", false).toBool()) {
		return Result::Skipped;
	}
	if (!renameFrom.isEmpty() || settings->value("Save/MetadataExiftoolSidecarNoExtension", false).toBool()) {
		const auto extensions = settings->value("Save/MetadataExiftoolExtensions", "jpg jpeg png gif mp4").toString().split(' ', Qt::SkipEmptyParts);
		if (hasSharedSidecar(path, extensions)) {
			return Result::Skipped;
		}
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
		if (sidecar.isEmpty() || !needsSidecarRepair(QFileInfo(sidecar), updateExisting) || !file.isFile()) {
			return Result::Skipped;
		}
		if (!renameFrom.isEmpty() && !QFileInfo::exists(sidecar)) {
			const QFileInfo previous(renameFrom);
			if (!previous.isFile() || previous.isSymbolicLink()) {
				return Result::Skipped;
			}
			if (!QFile::rename(renameFrom, sidecar)) {
				log(QStringLiteral("Could not rename sidecar file `%1` to `%2`").arg(renameFrom, sidecar), Logger::Warning);
				return Result::Failed;
			}
			log(QStringLiteral("Renamed sidecar file `%1` to `%2`").arg(renameFrom, sidecar), Logger::Info);
			if (!updateExisting && QFileInfo(sidecar).size() > 0) {
				return Result::Repaired;
			}
		}
		const auto mode = updateExisting ? Image::MetadataMode::RefreshSidecar : Image::MetadataMode::RepairSidecar;
		if (!image.updateMetadata(path, true, mode)) {
			log(QStringLiteral("Could not repair the sidecar file of `%1`").arg(path), Logger::Warning);
			return Result::Failed;
		}
		log(QStringLiteral("Repaired sidecar file `%1`").arg(sidecar), Logger::Info);
		return Result::Repaired;
	}
	return Result::Skipped;
}
