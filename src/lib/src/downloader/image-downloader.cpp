#include "downloader/image-downloader.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QSaveFile>
#include <QSettings>
#include <QSize>
#include <QTemporaryDir>
#include <QUuid>
#include <algorithm>
#include <utility>
#include "extension-rotator.h"
#include "external/ffmpeg.h"
#include "file-downloader.h"
#include "filename/filename.h"
#include "functions.h"
#include "logger.h"
#include "models/api/api.h"
#include "models/image.h"
#include "models/metadata-database/metadata-database.h"
#include "models/profile.h"
#include "models/sidecar-repair.h"
#include "models/site.h"
#include "models/source.h"
#include "network/network-reply.h"


/**
 * Register existing destination files that may be missing from the MD5 database.
 * Trust paths already registered for the source MD5, otherwise hash the existing file,
 * since a filename collision does not mean it contains the requested image.
 */
void ImageDownloader::registerExistingFiles(const QStringList &paths, bool retryUgoira) const
{
	QStringList registered = m_profile->md5Exists(m_image->md5());
	std::transform(registered.begin(), registered.end(), registered.begin(), QDir::toNativeSeparators);
	for (const QString &path : paths) {
		// A retried conversion registers only its output.
		if (!registered.contains(QDir::toNativeSeparators(path)) && (!retryUgoira || !needsUgoiraConversion(path))) {
			m_profile->addMd5(getFileMd5(path), path);
		}
	}
}


ImageDownloader::ImageDownloader(Profile *profile, QSharedPointer<Image> img, QString filename, QString path, int count, bool addMd5, bool startCommands, QObject *parent, bool loadTags, bool rotate, bool force, Image::Size size, bool postSave, bool forceExisting)
	: QObject(parent), m_profile(profile), m_image(std::move(img)), m_fileDownloader(false, this), m_filename(std::move(filename)), m_path(std::move(path)), m_loadTags(loadTags), m_count(count), m_addMd5(addMd5), m_startCommands(startCommands), m_writeError(false), m_rotate(rotate), m_force(force), m_postSave(postSave), m_forceExisting(forceExisting)
{
	setSize(size);
}

ImageDownloader::ImageDownloader(Profile *profile, QSharedPointer<Image> img, QStringList paths, int count, bool addMd5, bool startCommands, QObject *parent, bool rotate, bool force, Image::Size size, bool postSave, bool forceExisting)
	: QObject(parent), m_profile(profile), m_image(std::move(img)), m_fileDownloader(false, this), m_loadTags(false), m_paths(std::move(paths)), m_count(count), m_addMd5(addMd5), m_startCommands(startCommands), m_writeError(false), m_rotate(rotate), m_force(force), m_postSave(postSave), m_forceExisting(forceExisting)
{
	setSize(size);
}

// Save As may need a download to suggest a name. Force a private download so
// duplicate handling cannot move or update a registered file before confirmation.
ImageDownloader::ImageDownloader(Profile *profile, QSharedPointer<Image> img, std::function<QString()> chooseDestination, QObject *parent)
	: ImageDownloader(profile, std::move(img), QStringList(), 1, true, true, parent, true, true)
{
	const QString name = QUuid::createUuid().toString(QUuid::WithoutBraces) + ".tmp";
	m_temporaryPath = QDir::toNativeSeparators(QDir(profile->tempPath()).filePath(name));
	m_paths.append(m_temporaryPath);
	m_chooseDestination = std::move(chooseDestination);
}

ImageDownloader::~ImageDownloader()
{
	if (m_reply != nullptr) {
		m_reply->deleteLater();
	}
}

bool ImageDownloader::isRunning() const
{
	return m_reply != nullptr && m_reply->isRunning();
}

void ImageDownloader::setSize(Image::Size size)
{
	m_size = size == Image::Size::Unknown ? m_image->preferredDownloadSize() : size;
}

void ImageDownloader::setBlacklist(Blacklist *blacklist)
{
	m_blacklist = blacklist;
}

void ImageDownloader::save()
{
	if (!m_force && m_postSave) {
		m_image->restoreMetadataMd5(m_size, [this]() {
			const QStringList paths = m_paths.isEmpty() ? m_image->paths(m_filename, m_path, m_count) : m_paths;
			for (const QString &path : paths) {
				if (QFileInfo(path).isFile() && m_image->matchesFile(path)) {
					return true;
				}
			}
			return false;
		});
	} else {
		m_image->clearMetadataMd5();
	}

	// Try to build a path first if we don't need tags for the filename, to check for the "same dir" MD5 setting
	const int filenameTagLevel = m_filename.needExactTags(m_image->parentSite(), m_profile->getSettings());
	const bool filenameNeedExactTags = filenameTagLevel == 2 || (filenameTagLevel == 1 && m_image->hasUnknownTag());
	const QStringList paths = m_image->paths(m_filename, m_path, m_count);
	const QString md5Path = !m_paths.isEmpty() ? m_paths.first() : (!filenameNeedExactTags && !paths.isEmpty() ? paths.first() : QString());

	// Whether we will update the metadata of files that already exist, in which case we can't skip loading their details
	const auto fileExists = [](const QString &path) { return QFile::exists(path); };
	const QStringList &destinations = !m_paths.isEmpty() ? m_paths : paths;
	const bool destinationsExist = !destinations.isEmpty() && std::all_of(destinations.constBegin(), destinations.constEnd(), fileExists);
	const bool updateDestinations = destinationsExist && !metadataToUpdate(destinations).isEmpty();

	// Existing destinations can still need frame timings for a ugoira retry.
	const bool blacklistNeedTags = m_blacklist != nullptr && !m_blacklist->isEmpty() && m_image->tags().isEmpty();
	const bool retryUgoira = std::any_of(destinations.constBegin(), destinations.constEnd(), [this](const QString &path) { return needsUgoiraConversion(path); });
	const bool existing = !m_force && !updateDestinations && !blacklistNeedTags && !filenameNeedExactTags && !m_filename.needTemporaryFile(m_image->tokens(m_profile)) && destinationsExist;
	const auto md5Result = existing ? QPair<QString, QString>() : m_profile->md5Action(m_image->md5(), md5Path);
	const QString &md5action = md5Result.first;
	const bool ignoreDuplicate = md5action == "ignore" && QFile::exists(md5Result.second);
	const bool updateDuplicate = ignoreDuplicate && !metadataToUpdate(m_profile->md5Exists(m_image->md5())).isEmpty();
	// Save As can still download a deleted duplicate whose MD5 was retained.
	const bool saveDeleted = m_forceExisting && m_postSave && !ignoreDuplicate;
	if (existing || (md5action == "ignore" && !m_force && !saveDeleted && !updateDestinations && !updateDuplicate)) {
		if (retryUgoira) {
			connect(m_image.data(), &Image::finishedLoadingTags, this, &ImageDownloader::loadedSave);
			const bool writeMetadata = shouldWriteUgoiraMetadata();
			const int need = writeMetadata ? metadataNeedExactTags(m_profile->getSettings()) : 0;
			if (writeMetadata && (m_image->needsMetadataDetails() || need == 2 || (need == 1 && m_image->hasUnknownTag()))) {
				m_image->loadDetails();
			} else {
				m_image->loadUgoiraDetails();
			}
		} else {
			loadedSave(Image::LoadTagsResult::Ok);
		}
		return;
	}

	// Existing files whose metadata will be updated don't need to be downloaded again
	const bool existingToUpdate = !m_force && (updateDestinations || updateDuplicate);

	// A local MD5 duplicate does not need a file URL, but may still need details for naming or post-save operations.
	const bool reuseFile = !m_force && m_size != Image::Size::Thumbnail && !md5Path.isEmpty()
		&& !m_filename.needTemporaryFile(m_image->tokens(m_profile))
		&& (md5action == "copy" || md5action == "move" || md5action == "link" || md5action == "hardlink");
	const QStringList forcedTokens = m_image->parentSite()->getApis().first()->forcedTokens();
	const bool needFileUrl = !reuseFile && !existingToUpdate && (forcedTokens.contains("*") || forcedTokens.contains("file_url"));
	const bool needUgoiraData = (retryUgoira || !existingToUpdate) && m_image->extension() == QStringLiteral("zip") && m_profile->getSettings()->value("Save/ConvertUgoira", false).toBool();

	// If we use direct saving or don't want to load tags, we directly save the image
	const int globalNeedTags = needExactTags(m_profile->getSettings());
	const int localNeedTags = m_filename.needExactTags(m_image->parentSite(), m_profile->getSettings());
	const int needTags = qMax(globalNeedTags, localNeedTags);
	const bool filenameNeedTags = needTags == 2 || (needTags == 1 && m_image->hasUnknownTag());
	const bool loadSaveTags = filenameNeedTags && (m_chooseDestination || (m_loadTags && m_paths.isEmpty()));
	const int metadataTagLevel = existingToUpdate ? metadataNeedExactTags(m_profile->getSettings()) : 0;
	const bool metadataNeedTags = metadataTagLevel == 2 || (metadataTagLevel == 1 && m_image->hasUnknownTag());

	// The database needs the post's tags and date even if no template uses them.
	const bool databaseNeedsDetails = m_postSave && m_size != Image::Size::Thumbnail
		&& (existingToUpdate || !destinationsExist || m_force) && m_image->needsMetadataDetails();
	const bool needDetails = blacklistNeedTags || needFileUrl || metadataNeedTags || databaseNeedsDetails || loadSaveTags;
	if (!needDetails && !needUgoiraData) {
		loadedSave(Image::LoadTagsResult::Ok);
		return;
	}

	// If the details are only needed to update the metadata of existing files, failing to load them is not an error
	// MD5 duplicates are skipped no matter their filename or tags
	m_detailsOnlyForUpdate = !retryUgoira && existingToUpdate && (ignoreDuplicate || (!blacklistNeedTags && !filenameNeedExactTags));

	connect(m_image.data(), &Image::finishedLoadingTags, this, &ImageDownloader::loadedSave);
	if (needDetails) {
		log(QStringLiteral("Not enough information to directly load the image (from blacklist: %1 / from file url: %2 / from filename tags: %3/%4 / from metadata update: %5)").arg(blacklistNeedTags).arg(needFileUrl).arg(filenameNeedTags).arg(needTags).arg(metadataNeedTags || databaseNeedsDetails), Logger::Info);
		m_image->loadDetails();
	} else {
		// Danbooru accepts API keys on the JSON metadata endpoint but rejects them on HTML posts.
		m_image->loadUgoiraDetails();
	}
}

int ImageDownloader::needExactTags(QSettings *settings) const
{
	int need = 0;

	// Check external log files
	const auto logFiles = getExternalLogFiles(settings);
	for (auto it = logFiles.constBegin(); it != logFiles.constEnd(); ++it) {
		need = qMax(need, Filename(it.value().value("content").toString()).needExactTags(nullptr, settings));
		if (need == 2) {
			return need;
		}
	}

	// Check commands
	static const QStringList settingNames {
		"Exec/tag_before",
		"Exec/image",
		"Exec/tag_after",
		"Exec/SQL/before",
		"Exec/SQL/tag_before",
		"Exec/SQL/image",
		"Exec/SQL/tag_after",
		"Exec/SQL/after",
	};
	for (const QString &setting : settingNames) {
		const QString value = settings->value(setting, "").toString();
		if (value.isEmpty()) {
			continue;
		}

		need = qMax(need, Filename(value).needExactTags(nullptr, settings));
		if (need == 2) {
			return need;
		}
	}

	// Check metadata
	return qMax(need, metadataNeedExactTags(settings));
}

int ImageDownloader::metadataNeedExactTags(QSettings *settings) const
{
	int need = 0;

	// Check Exiftool metadata
	for (const auto &pair : getMetadataExiftool(settings)) {
		need = qMax(need, Filename(pair.second).needExactTags(m_image->parentSite(), settings));
		if (need == 2) {
			return need;
		}
	}

	#ifdef WIN_FILE_PROPS
		// Check Windows Property System
		for (const auto &pair : getMetadataPropsys(settings)) {
			need = qMax(need, Filename(pair.second).needExactTags(m_image->parentSite(), settings));
			if (need == 2) {
				return need;
			}
		}
	#endif

	return need;
}

/**
 * Check whether the metadata of already existing files for this image should be updated.
 *
 * @param paths The existing files, used to get a date if the image does not have one.
 */
bool ImageDownloader::shouldUpdateMetadata(const QStringList &paths) const
{
	if (m_force || !m_postSave || m_size == Image::Size::Thumbnail) {
		return false;
	}

	// Updating metadata requires the metadata database, to know which posts were already fetched from each website
	QSettings *settings = m_profile->getSettings();
	if (!settings->value("Save/MetadataDatabase", false).toBool() || !settings->value("Save/MetadataUpdateExisting", false).toBool()) {
		return false;
	}
	MetadataDatabase *database = m_profile->metadataDatabase();
	if (database == nullptr || !database->load()) {
		return false;
	}

	// Posts not fetched yet from the current website are always updated once
	// Posts without ID can't be stored in the database, so we consider them already fetched
	if (m_image->id() > 0 && !database->exists(m_image->parentSite()->url(), QString::number(m_image->id()), m_image->md5())) {
		return true;
	}

	// Already fetched posts are only refreshed if enabled, while they are younger than the max age
	const int maxAge = settings->value("Save/MetadataRefreshMaxAge", 7).toInt();
	if (!settings->value("Save/MetadataRefresh", false).toBool() || maxAge <= 0) {
		return false;
	}

	QDateTime date = m_image->metadataDate(m_profile, true);

	// Fallback to the file modification date, which is either the date set when saving it or the download date, as updating metadata doesn't change it
	// We don't use the creation date as only Windows can set it, and Exiftool resets it on other platforms when writing metadata
	if (!date.isValid()) {
		for (const QString &path : paths) {
			const QFileInfo info(path);
			if (info.exists()) {
				date = info.lastModified();
				break;
			}
		}
	}

	// If we can't know the age, we only skip loading the details when we have no file to check yet
	if (!date.isValid()) {
		return true;
	}

	return date.secsTo(QDateTime::currentDateTime()) <= static_cast<qint64>(maxAge) * 24 * 60 * 60;
}

/**
 * Get the existing files among the given ones whose metadata should be updated.
 * That's all of them if updating metadata is enabled for this image, otherwise only those whose sidecar file is missing,
 * when metadata is only written to sidecar files (as it then holds all of their metadata).
 *
 * @param paths The files to check.
 * @param sidecarOnly Set to whether only missing sidecar files should be written, leaving the files themselves untouched.
 * @return The existing files to update.
 */
QStringList ImageDownloader::metadataToUpdate(const QStringList &paths, bool *sidecarOnly) const
{
	if (m_force || !m_postSave || m_size == Image::Size::Thumbnail) {
		return {};
	}

	const bool databaseEnabled = m_profile->getSettings()->value("Save/MetadataDatabase", false).toBool();
	QStringList existing;
	for (const QString &path : paths) {
		// Keep the ZIP intact for conversion. When the animation already exists,
		// check its identity below before refreshing it or repairing its sidecar.
		QString destination = path;
		if (QFile::exists(path) && !needsUgoiraConversion(path, databaseEnabled ? &destination : nullptr) && !destination.isEmpty()) {
			existing.append(destination);
		}
	}
	existing.removeDuplicates();
	if (existing.isEmpty()) {
		return {};
	}

	const bool updateAll = shouldUpdateMetadata(existing);
	if (sidecarOnly != nullptr) {
		*sidecarOnly = !updateAll;
	}

	QStringList ret;
	for (const QString &path : existing) {
		// Otherwise, only repair missing sidecar files
		if (!updateAll) {
			const QString sidecar = m_image->onlySidecarPath(path);
			if (sidecar.isEmpty() || QFile::exists(sidecar)) {
				continue;
			}
		}

		// Never write the metadata of this image into another one
		if (!m_image->matchesFile(path)) {
			log(QStringLiteral("Not updating the metadata of `%1`, as it may be another image").arg(path), Logger::Debug);
			continue;
		}

		ret.append(path);
	}
	return ret;
}

// A previously saved post may first reveal its gallery on a later download.
// Only complete the matching database row, independently of the file refresh settings.
void ImageDownloader::fillMissingGallery(const QStringList &paths) const
{
	if (m_force || !m_postSave || m_size == Image::Size::Thumbnail || m_image->id() == 0
		|| !m_profile->getSettings()->value("Save/MetadataDatabase", false).toBool()) {
		return;
	}

	const GalleryMetadata gallery = m_image->galleryMetadata();
	if (gallery.isEmpty() || m_image->md5().isEmpty()) {
		return;
	}

	MetadataDatabase *database = m_profile->metadataDatabase();
	if (!database) {
		return;
	}
	for (const QString &path : paths) {
		if (QFileInfo(path).isFile() && m_image->matchesFile(path)) {
			database->fillMissingGallery(m_image->md5(), m_image->parentSite()->url(), QString::number(m_image->id()), gallery);
			return;
		}
	}
}

/**
 * Update the metadata of the given existing files, if enabled in the settings or if their sidecar file is missing.
 */
ImageDownloader::MetadataUpdate ImageDownloader::updateExistingMetadata(const QStringList &paths)
{
	bool sidecarOnly = false;
	const QStringList toUpdate = metadataToUpdate(paths, &sidecarOnly);
	if (toUpdate.isEmpty()) {
		fillMissingGallery(paths);
		return MetadataUpdate::Skipped;
	}

	bool ok = true;
	for (const QString &path : toUpdate) {
		const QString sidecar = m_image->onlySidecarPath(path);
		if (!sidecar.isEmpty() && !QFile::exists(sidecar)) {
			log(QStringLiteral("Repairing the missing sidecar file of `%1`").arg(path), Logger::Info);
		}
		if (!m_image->updateMetadata(path, useTemporaryDirectory(), sidecarOnly)) {
			log(QStringLiteral("Could not update the metadata of `%1`").arg(path), Logger::Warning);
			ok = false;
		}
	}

	return ok ? MetadataUpdate::Written : MetadataUpdate::Failed;
}

void ImageDownloader::abort()
{
	m_image->abortTags();
	if (m_reply != nullptr && m_reply->isRunning()) {
		m_reply->abort();
	}
}

void ImageDownloader::loadedSave(Image::LoadTagsResult result)
{
	disconnect(m_image.data(), &Image::finishedLoadingTags, this, &ImageDownloader::loadedSave);

	// Detect error when loading an image's tags
	const bool detailsFailed = result != Image::LoadTagsResult::Ok;
	if (detailsFailed && !m_detailsOnlyForUpdate) {
		emit saved(m_image, makeResult({ "" }, Image::SaveResult::DetailsLoadError));
		return;
	}
	if (detailsFailed) {
		log(QStringLiteral("Could not load the details needed to update the metadata of existing files"), Logger::Warning);
	}

	// Get the download path from the image if possible
	bool needRandomTemporaryFile = false;
	if (m_paths.isEmpty()) {
		m_paths = m_image->paths(m_filename, m_path, m_count);

		// If we still don't have any paths, that means the filename is invalid
		if (m_paths.isEmpty()) {
			log(QStringLiteral("No path could be generated for filename: '%1'").arg(m_filename.format()), Logger::Error);
			emit saved(m_image, makeResult({ "" }, Image::SaveResult::Error));
			return;
		}

		// Use a random temporary file if we need the MD5 or equivalent
		needRandomTemporaryFile = m_filename.needTemporaryFile(m_image->tokens(m_profile));
	}

	if (m_temporaryPath.isEmpty()) {
		// When a temporary directory is set, new files are written there, and only moved to their destination once processed.
		// Moving or linking an existing file (see Image::preSave) writes no new data and must stay on the same drive, so it stays next to the destination.
		bool stage = useTemporaryDirectory();
		if (stage && !m_force && m_size != Image::Size::Thumbnail) {
			const QString md5action = m_profile->md5Action(m_image->md5(), m_paths.first()).first;
			stage = md5action != "move" && md5action != "link" && md5action != "hardlink";
		}

		if (stage || needRandomTemporaryFile) {
			const QString tmpDir = !m_path.isEmpty() && !stage ? m_path : m_profile->tempPath();
			m_temporaryPath = tmpDir + QDir::separator() + QUuid::createUuid().toString().mid(1, 36) + ".tmp";
		} else {
			m_temporaryPath = m_paths.first() + ".tmp";
		}
	}

	// Check if the image is blacklisted
	if (m_blacklist != nullptr) {
		const QStringList &detected = m_blacklist->match(m_image->tokens(m_profile));
		if (!detected.isEmpty()) {
			log(QStringLiteral("Image contains blacklisted tags: '%1'").arg(detected.join("', '")), Logger::Info);
			emit saved(m_image, makeResult(m_paths, Image::SaveResult::Blacklisted));
			return;
		}
	}

	// Try to save the image if it's already loaded or exists somewhere else on disk
	if (!m_force) {
		// Check if the destination files already exist
		bool allExists = true;
		for (const QString &path : qAsConst(m_paths)) {
			if (!QFile::exists(path)) {
				allExists = false;
				break;
			}
		}
		if (allExists) {
			log(QStringLiteral("File already exists: `%1`").arg(m_paths.first()), Logger::Info);
			if (m_addMd5) {
				registerExistingFiles(m_paths);
			}
			const auto update = detailsFailed ? MetadataUpdate::Skipped : updateExistingMetadata(m_paths);
			auto results = makeResult(m_paths, Image::SaveResult::AlreadyExistsDisk);
			bool metadataOk = update != MetadataUpdate::Failed;
			const bool converted = processExistingFiles(results, metadataOk);
			if (update == MetadataUpdate::Written || converted) {
				m_image->saveToMetadataDatabase(metadataOk);
			}
			emit saved(m_image, results);
			return;
		}

		// Never save a new file without the details it needs, if the file is not skipped after all
		if (detailsFailed && m_profile->md5Action(m_image->md5(), m_paths.first()).first != "ignore") {
			emit saved(m_image, makeResult({ "" }, Image::SaveResult::DetailsLoadError));
			return;
		}

		// If we don't need any loading, we can return already
		Image::SaveResult res = m_image->preSave(m_temporaryPath, m_size, m_paths.first());
		if (res == Image::SaveResult::AlreadyExistsMd5 && !detailsFailed
			&& updateExistingMetadata(m_profile->md5Exists(m_image->md5())) == MetadataUpdate::Written) {
			m_image->saveToMetadataDatabase();
		}
		if (res != Image::SaveResult::NotLoaded && (res != Image::SaveResult::AlreadyExistsDeletedMd5 || !m_forceExisting)) {
			QList<ImageSaveResult> preResult {{ m_paths.first(), m_size, res }};

			if (res == Image::SaveResult::Saved || res == Image::SaveResult::Copied || res == Image::SaveResult::Moved || res == Image::SaveResult::Shortcut || res == Image::SaveResult::Linked) {
				preResult = afterTemporarySave(res);
			}

			emit saved(m_image, preResult);
			return;
		}
	}

	// A new download may contain a replacement file. Hash the bytes we receive.
	m_image->clearMetadataMd5();
	m_url = m_image->url(m_size);

	if (m_url.isEmpty()) {
		log(QStringLiteral("Image without URL found for '%1'").arg(m_paths.first()), Logger::Warning);
		emit saved(m_image, makeResult(m_paths, Image::SaveResult::NetworkError));
		return;
	}

	log(QStringLiteral("Loading and saving image from `%1` in `%2`").arg(m_url.toString(), m_paths.first()));
	loadImage();
}

void ImageDownloader::loadImage(bool rateLimit)
{
	connect(&m_fileDownloader, &FileDownloader::success, this, &ImageDownloader::success, Qt::UniqueConnection);
	connect(&m_fileDownloader, &FileDownloader::networkError, this, &ImageDownloader::networkError, Qt::UniqueConnection);
	connect(&m_fileDownloader, &FileDownloader::writeError, this, &ImageDownloader::writeError, Qt::UniqueConnection);

	// Delete previous replies for retries
	if (m_reply != nullptr) {
		m_reply->deleteLater();
	}

	// Load the image directly on the disk
	Site *site = m_image->parentSite();
	m_reply = site->get(site->fixUrl(m_url.toString()), rateLimit ? Site::QueryType::Retry : Site::QueryType::Img, m_image->parentUrl(), QStringLiteral("image"), m_image.data());
	m_reply->setParent(this);
	connect(m_reply, &NetworkReply::downloadProgress, this, &ImageDownloader::downloadProgressImage);

	// Create download root directory
	const QString rootDir = m_temporaryPath.section(QDir::separator(), 0, -2);
	if (!QDir(rootDir).exists() && !QDir().mkpath(rootDir)) {
		log(QStringLiteral("Impossible to create the destination folder: %1.").arg(rootDir), Logger::Error);
		emit saved(m_image, makeResult(m_paths, Image::SaveResult::Error));
		return;
	}

	// If we can't start writing for some reason, return an error
	if (!m_fileDownloader.start(m_reply, m_temporaryPath)) {
		emit saved(m_image, makeResult(m_paths, Image::SaveResult::Error));
		return;
	}
}

void ImageDownloader::downloadProgressImage(qint64 v1, qint64 v2)
{
	if (m_image->fileSize() == 0 || m_image->fileSize() < v2 / 2) {
		m_image->setFileSize(v2, currentSize());
	}

	emit downloadProgress(m_image, v1, v2);
}

Image::Size ImageDownloader::currentSize() const
{
	return m_tryingSample ? Image::Size::Sample : m_size;
}

QList<ImageSaveResult> ImageDownloader::makeResult(const QStringList &paths, Image::SaveResult result) const
{
	const Image::Size size = currentSize();

	QList<ImageSaveResult> res;
	for (const QString &path : paths) {
		res.append({ path, size, result });
	}
	return res;
}

void ImageDownloader::writeError()
{
	emit saved(m_image, makeResult(m_paths, Image::SaveResult::Error));
}

void ImageDownloader::networkError(NetworkReply::NetworkError error, const QString &msg)
{
	if (error == NetworkReply::NetworkError::ContentNotFoundError) {
		QSettings *settings = m_profile->getSettings();
		ExtensionRotator *extensionRotator = m_image->extensionRotator();

		const bool sampleFallback = settings->value("Save/samplefallback", true).toBool();
		const bool shouldFallback = m_size == Image::Size::Full && sampleFallback && !m_image->url(Image::Size::Sample).isEmpty();
		const QString newExt = extensionRotator != nullptr ? extensionRotator->next() : QString();

		if (m_rotate && !newExt.isEmpty()) {
			m_url = setExtension(m_image->url(m_size), newExt);
			log(QStringLiteral("Image not found. New try with extension %1 (%2)...").arg(newExt, m_url.toString()));
			m_image->setUrl(m_url);
			loadImage();
		} else if (shouldFallback && !m_tryingSample) {
			m_url = m_image->url(Image::Size::Sample);
			m_tryingSample = true;
			log(QStringLiteral("Image not found. New try with its sample (%1)...").arg(m_url.toString()), Logger::Warning);
			m_image->setUrl(m_url);
			loadImage();
		} else {
			m_tryingSample = false;
			log(QStringLiteral("Image not found."));
			emit saved(m_image, makeResult(m_paths, Image::SaveResult::NotFound));
		}
	} else if (error != NetworkReply::NetworkError::OperationCanceledError) {
		// "HostNotFoundError" might be caused by network loss, so we emit a blocking "Error" instead
		if (error == NetworkReply::NetworkError::HostNotFoundError || msg.contains("unreachable")) {
			log(QStringLiteral("Host '%1' not found for the image: `%2`: %3 (%4)").arg(m_reply->url().host(), m_image->url().toString()).arg(error).arg(msg), Logger::Error);
			emit saved(m_image, makeResult(m_paths, Image::SaveResult::Error));
			return;
		}

		// Detect HTTP 429 / 503 / 509 usage limit reached
		const int statusCode = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		if (statusCode == 429 || statusCode == 503 || statusCode == 509) {
			log(QStringLiteral("Rate limit reached (%1) for the image `%2`. New try.").arg(QString::number(statusCode), m_image->url().toString()), Logger::Warning);
			loadImage(true);
			return;
		}

		log(QStringLiteral("Network error for the image: `%1`: %2 (%3)").arg(m_image->url().toString()).arg(error).arg(msg), Logger::Error);
		emit saved(m_image, makeResult(m_paths, Image::SaveResult::NetworkError));
	}
}

void ImageDownloader::success()
{
	// Handle network redirects
	const QUrl redirect = m_reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
	if (!redirect.isEmpty()) {
		// Detect Cloudflare redirects to error or home pages
		if (m_reply->rawHeader("server") == "cloudflare" && getExtension(m_url) != getExtension(redirect)) {
			log(QStringLiteral("Cloudflare redirect image `%1` to `%2` ignored").arg(m_url.toString(), redirect.toString()), Logger::Info);
			QFile::remove(m_temporaryPath);
			emit saved(m_image, makeResult(m_paths, Image::SaveResult::NetworkError));
			return;
		}

		log(QStringLiteral("Redirecting image `%1` to `%2`").arg(m_url.toString(), redirect.toString()), Logger::Info);
		m_url = redirect;
		loadImage();
		return;
	}

	emit saved(m_image, afterTemporarySave(Image::SaveResult::Saved));
}

static bool canReplaceUgoiraOutput(const QSettings *settings)
{
	// A retained ZIP alongside its output should not trigger conversion on every save.
	return settings->value("Save/ConvertUgoiraOverwrite", true).toBool()
		&& settings->value("Save/ConvertUgoiraDeleteOriginal", false).toBool();
}

bool ImageDownloader::needsUgoiraConversion(const QString &path, QString *existingOutput) const
{
	if (!m_postSave || m_force || currentSize() != Image::Size::Full || getExtension(path) != QStringLiteral("zip") || m_image->extension() != QStringLiteral("zip")) {
		return false;
	}
	const auto *settings = m_profile->getSettings();
	if (!settings->value("Save/ConvertUgoira", false).toBool() || !QFileInfo(path).isFile()) {
		return false;
	}
	const QString format = settings->value("Save/ConvertUgoiraFormat", "gif").toString();
	const QString output = setExtension(path, format);
	const QFileInfo target(output);
	if (!target.exists() || (canReplaceUgoiraOutput(settings) && target.isFile() && !target.isSymLink())) {
		return true;
	}
	if (existingOutput != nullptr) {
		*existingOutput = target.isFile() && !target.isSymLink() ? output : QString();
	}
	return false;
}

bool ImageDownloader::shouldWriteUgoiraMetadata() const
{
	// With the database off a retry just converts the archive, as before.
	return m_profile->getSettings()->value("Save/MetadataDatabase", false).toBool() && !m_image->md5().isEmpty();
}

bool ImageDownloader::processExistingFiles(QList<ImageSaveResult> &results, bool &metadataOk)
{
	// Check once before any converted output becomes the image's save path.
	const bool writeMetadata = m_image->extension() == QStringLiteral("zip") && shouldWriteUgoiraMetadata();
	bool converted = false;
	for (auto &result : results) {
		if (result.result != Image::SaveResult::AlreadyExistsDisk || !needsUgoiraConversion(result.path)) {
			continue;
		}
		result = retryUgoiraConversion(result.path);
		if (!writeMetadata || result.result != Image::SaveResult::Saved) {
			continue;
		}

		// The animation is a new download for the metadata database, even
		// if the ZIP predates the database and updates are turned off.
		converted = true;
		if (!m_image->updateMetadata(result.path, useTemporaryDirectory())) {
			log(QStringLiteral("Could not write metadata to the converted animation `%1`").arg(result.path), Logger::Warning);
			metadataOk = false;
		}
	}
	return converted;
}

static bool saveUgoiraOutput(const QString &converted, const QString &target, bool replace)
{
	if (!replace) {
		return QFile::rename(converted, target);
	}

	// Keep the previous output intact until the entire replacement is on the
	// destination filesystem, even when the conversion ran on another drive.
	QFile source(converted);
	QSaveFile output(target);
	if (!source.open(QIODevice::ReadOnly) || source.size() == 0 || !output.open(QIODevice::WriteOnly)) {
		return false;
	}
	while (!source.atEnd()) {
		const QByteArray chunk = source.read(1024 * 1024);
		if (chunk.isEmpty() || output.write(chunk) != chunk.size()) {
			return false;
		}
	}
	return output.pos() == source.size() && output.commit();
}

ImageSaveResult ImageDownloader::retryUgoiraConversion(const QString &path)
{
	const ImageSaveResult error { path, currentSize(), Image::SaveResult::Error };
	const auto frames = m_image->ugoiraFrameInformation();
	if (frames.isEmpty()) {
		log(QStringLiteral("No ugoira frame timings available for `%1`, keeping the ZIP").arg(path), Logger::Warning);
		return error;
	}
	const auto *settings = m_profile->getSettings();
	const QString format = settings->value("Save/ConvertUgoiraFormat", "gif").toString();
	const QString target = setExtension(path, format);
	const bool replace = canReplaceUgoiraOutput(settings) && QFile::exists(target);
	const QFileInfo original(path);
	const auto modified = original.lastModified();
	const auto size = original.size();
	const QString md5 = m_image->md5();

	// Verify a private copy before converting. Even a registered filename can
	// point to a different ZIP.
	QTemporaryDir temp(QDir(m_profile->tempPath()).filePath("grabber-ugoira-XXXXXX"));
	const QString zip = temp.filePath("input.zip");
	if (!temp.isValid() || !QFile::copy(path, zip)) {
		log(QStringLiteral("Could not copy ugoira ZIP `%1` for conversion").arg(path), Logger::Error);
		return error;
	}
	const QString actualMd5 = getFileMd5(zip);
	if (actualMd5.isEmpty() || (!md5.isEmpty() && actualMd5.compare(md5, Qt::CaseInsensitive) != 0)) {
		log(QStringLiteral("Existing ZIP `%1` does not match the requested ugoira").arg(path), Logger::Warning);
		return error;
	}

	log(QStringLiteral("Retrying ugoira conversion from `%1` to `%2`").arg(path, target), Logger::Info);
	const int timeout = settings->value("Save/ConvertUgoiraTimeout", 30000).toInt();
	const QString converted = FFmpeg::convertUgoira(zip, frames, format, false, false, timeout);
	if (converted == zip) {
		return error;
	}
	if (!saveUgoiraOutput(converted, target, replace)) {
		log(QStringLiteral("Could not save converted ugoira to `%1`").arg(target), Logger::Error);
		return error;
	}

	const QFileInfo current(path);
	if (settings->value("Save/ConvertUgoiraDeleteOriginal", false).toBool() && current.size() == size && current.lastModified() == modified && QFile::remove(path)) {
		m_profile->removeMd5(actualMd5, path);
	}
	if (m_addMd5) {
		m_profile->addMd5(actualMd5, target);
	}
	m_image->setSavePath(target, currentSize());
	return { target, currentSize(), Image::SaveResult::Saved };
}

QList<ImageSaveResult> ImageDownloader::afterTemporarySave(Image::SaveResult saveResult)
{
	QSettings *settings = m_profile->getSettings();

	const Image::Size size = currentSize();

	const QString previousPath = m_image->savePath(size);
	m_image->setSavePath(m_temporaryPath, size);

	// Load size if necessary
	if (m_image->size(size).isEmpty()) {
		QImageReader reader(m_temporaryPath);
		QSize imgSize = reader.size();
		if (imgSize.isValid()) {
			m_image->setSize(imgSize, size);
		}
	}

	// Resize image if necessary
	bool maxWidthEnabled = settings->value("ImageSize/maxWidthEnabled", false).toBool();
	bool maxHeightEnabled = settings->value("ImageSize/maxHeightEnabled", false).toBool();
	QSize resizeBox = m_image->size(size);
	if (!resizeBox.isEmpty() && (maxWidthEnabled || maxHeightEnabled)) {
		int maxWidth = settings->value("ImageSize/maxWidth", 1000).toInt();
		if (maxWidthEnabled && resizeBox.width() > maxWidth) {
			resizeBox.setWidth(maxWidth);
		}
		int maxHeight = settings->value("ImageSize/maxHeight", 1000).toInt();
		if (maxHeightEnabled && resizeBox.height() > maxHeight) {
			resizeBox.setHeight(maxHeight);
		}
		if (resizeBox != m_image->size(size)) {
			QImage img(m_temporaryPath);
			img = img.scaled(resizeBox, Qt::KeepAspectRatio, Qt::SmoothTransformation);
			img.save(m_temporaryPath, m_image->extension().toStdString().c_str());
		}
	}

	if (!m_filename.format().isEmpty()) {
		m_paths = m_image->paths(m_filename, m_path, m_count);
	}

	// If the MD5 was not provided by the website, it must be calculated before the temporary file is moved
	m_image->md5();

	// Resolve the final path before registration, conversion, commands or metadata.
	if (m_chooseDestination) {
		const QString path = m_chooseDestination();
		if (path.isEmpty()) {
			QFile::remove(m_temporaryPath);
			m_image->setSavePath(previousPath, size);
			return {};
		}
		m_paths = QStringList { path };
	}

	const bool stage = useTemporaryDirectory() && (saveResult == Image::SaveResult::Saved || saveResult == Image::SaveResult::Copied);
	// Staged downloads used to register and skip any ZIP discovered after downloading.
	const bool retryUgoira = !stage || settings->value("Save/MetadataDatabase", false).toBool();

	// Some destinations can already exist, when there are several or when the MD5 was not known before downloading the file
	// They are registered before updating their metadata, as writing it into a file changes its hash
	if (m_addMd5 && !m_chooseDestination) {
		QStringList existingPaths;
		for (const QString &path : qAsConst(m_paths)) {
			if (QFile::exists(path)) {
				existingPaths.append(path);
			}
		}
		if (!existingPaths.isEmpty()) {
			registerExistingFiles(existingPaths, retryUgoira);
		}
	}

	// A single database entry covers all destinations, including existing copies.
	// Wait for all writes before deciding whether the post needs a retry.
	const MetadataUpdate update = updateExistingMetadata(m_paths);
	bool metadataOk = update != MetadataUpdate::Failed;
	auto results = stage ? processAndMove(saveResult, metadataOk) : moveAndProcess(saveResult, metadataOk);
	const bool savedNew = std::any_of(results.constBegin(), results.constEnd(), [saveResult](const ImageSaveResult &file) {
		return file.result == saveResult;
	});
	const bool converted = retryUgoira && processExistingFiles(results, metadataOk);
	if (m_chooseDestination && !savedNew && !converted) {
		m_image->setSavePath(previousPath, size);
	}
	if (m_postSave && (update == MetadataUpdate::Written || savedNew || converted)) {
		m_image->saveToMetadataDatabase(metadataOk);
	}
	return results;
}

QList<ImageSaveResult> ImageDownloader::moveAndProcess(Image::SaveResult saveResult, bool &metadataOk)
{
	const QString multipleFiles = m_profile->getSettings()->value("Save/multiple_files", "copy").toString();
	const Image::Size size = currentSize();
	QString suffix;
	#ifdef Q_OS_WIN
		if (saveResult == Image::SaveResult::Shortcut) {
			suffix = ".lnk";
		}
	#endif

	QFile tmp(m_temporaryPath + suffix);
	bool moved = false;

	QList<ImageSaveResult> result;
	for (const QString &file : qAsConst(m_paths)) {
		QString path = file + suffix;

		// Don't overwrite already existing files
		if (QFile::exists(file) || (!suffix.isEmpty() && QFile::exists(path))) {
			log(QStringLiteral("File already exists: `%1`").arg(file), Logger::Info);
			result.append({ path, size, Image::SaveResult::AlreadyExistsDisk });
			continue;
		}

		const QString dir = path.section(QDir::separator(), 0, -2);
		if (!QDir(dir).exists() && !QDir().mkpath(dir)) {
			log(QStringLiteral("Impossible to create the destination folder: %1.").arg(dir), Logger::Error);
			result.append({ path, size, Image::SaveResult::Error });
			continue;
		}

		if (!moved) {
			if (!tmp.rename(path)) {
				log(QStringLiteral("Error renaming from `%1` to `%2`").arg(tmp.fileName(), path), Logger::Error);
				result.append({ path, size, Image::SaveResult::Error });
				continue;
			} else {
				moved = true;
			}
		} else if (multipleFiles == "link") {
			#ifdef Q_OS_WIN
				bool ok = tmp.link(path + ".lnk");
			#else
				bool ok = tmp.link(path);
			#endif
			if (!ok) {
				log(QStringLiteral("Error creating link from `%1` to `%2`").arg(tmp.fileName(), path), Logger::Error);
				result.append({ path, size, Image::SaveResult::Error });
				continue;
			}
		} else {
			if (!tmp.copy(path)) {
				log(QStringLiteral("Error copying from `%1` to `%2`").arg(tmp.fileName(), path), Logger::Error);
				result.append({ path, size, Image::SaveResult::Error });
				continue;
			}
		}

		if (m_postSave) {
			const auto processed = m_image->postSave(path, size, saveResult, m_addMd5, m_startCommands, m_count);
			path = processed.path;
			metadataOk = metadataOk && processed.metadataWritten;
		}
		result.append({ path, size, saveResult });
	}

	if (!moved) {
		tmp.remove();
	}

	return result;
}

/**
 * Whether new files should be downloaded and processed in the temporary directory before being moved to their
 * destination. Only enabled when the user explicitly sets a temporary directory, to keep the default behaviour.
 */
bool ImageDownloader::useTemporaryDirectory() const
{
	// Profile::tempPath() falls back to the system default when the directory does not exist
	const QString override = m_profile->getSettings()->value("tempPathOverride").toString();
	return m_postSave && !override.isEmpty() && QFileInfo(override).isDir();
}

/**
 * Process the temporary file (conversions, metadata, sidecar files...) in a work directory inside the temporary
 * directory, then move the resulting files to each destination.
 */
QList<ImageSaveResult> ImageDownloader::processAndMove(Image::SaveResult saveResult, bool &metadataOk)
{
	const QString multipleFiles = m_profile->getSettings()->value("Save/multiple_files", "copy").toString();
	const Image::Size size = currentSize();

	// Don't overwrite already existing files
	QList<ImageSaveResult> result;
	QList<int> targets;
	for (int i = 0; i < m_paths.count(); ++i) {
		const QString &path = m_paths[i];
		if (QFile::exists(path)) {
			log(QStringLiteral("File already exists: `%1`").arg(path), Logger::Info);
			result.append({ path, size, Image::SaveResult::AlreadyExistsDisk });
		} else {
			result.append({ path, size, Image::SaveResult::Error });
			targets.append(i);
		}
	}
	if (targets.isEmpty()) {
		QFile::remove(m_temporaryPath);
		return result;
	}

	// Give the file its final name in a work directory, since conversions and sidecar files depend on it
	const QFileInfo firstTarget(m_paths[targets.first()]);
	QTemporaryDir workDir(m_profile->tempPath() + QDir::separator() + "grabber-save-XXXXXX");
	const QString workPath = QDir::toNativeSeparators(workDir.filePath(firstTarget.fileName()));
	if (!workDir.isValid() || !QFile(m_temporaryPath).rename(workPath)) {
		log(QStringLiteral("Error moving `%1` to the temporary work directory `%2`").arg(m_temporaryPath, workDir.path()), Logger::Error);
		QFile::remove(m_temporaryPath);
		return result;
	}
	const auto processed = m_image->processFile(workPath, firstTarget.filePath());
	metadataOk = metadataOk && processed.metadataWritten;
	const QString processedName = QFileInfo(processed.path).fileName();
	const bool renamed = processedName != firstTarget.fileName();

	// Every file produced by the processing (converted file, sidecar files...) shares the base name of the original file
	const QString baseName = firstTarget.completeBaseName();
	QStringList workFiles = QDir(workDir.path()).entryList(QDir::Files | QDir::Hidden);
	workFiles.removeIf([](const QString &name) { return name.endsWith("_exiftool_tmp"); });
	// Publish the main file first. If it loses a race, leave the other file's sidecar alone.
	if (!workFiles.removeOne(processedName)) {
		return result;
	}
	workFiles.prepend(processedName);

	QString firstMainPath;
	for (int t = 0; t < targets.count(); ++t) {
		const int index = targets[t];
		const QFileInfo target(m_paths[index]);
		const bool last = t == targets.count() - 1;
		const auto destination = [&](const QString &name) {
			// An unchanged main file and its sidecars (e.g. "a.jpeg.xmp") keep this destination's own file name and extension
			QString targetName = name;
			if (!renamed && name.startsWith(processedName)) {
				targetName = target.fileName() + name.mid(processedName.length());
			} else if (name.startsWith(baseName)) {
				targetName = target.completeBaseName() + name.mid(baseName.length());
			}
			return QDir::toNativeSeparators(QDir::cleanPath(target.dir().filePath(targetName)));
		};

		const QString dir = target.path();
		if (!QDir(dir).exists() && !QDir().mkpath(dir)) {
			log(QStringLiteral("Impossible to create the destination folder: %1.").arg(dir), Logger::Error);
			continue;
		}

		// Only a processed file allowed to overwrite an existing one may replace the main file at the first destination
		// Other destinations were not checked by the processing, and a file created there in the meantime must be kept
		const bool link = !firstMainPath.isEmpty() && multipleFiles == "link";
		#ifdef Q_OS_WIN
			const QString linkSuffix = link ? ".lnk" : "";
		#else
			const QString linkSuffix;
		#endif
		const QString mainDest = destination(processedName);
		const bool replaceMain = t == 0 && renamed && processed.overwrite;
		if (!replaceMain && (QFile::exists(mainDest) || QFile::exists(mainDest + linkSuffix))) {
			log(QStringLiteral("File already exists: `%1`").arg(QFile::exists(mainDest) ? mainDest : mainDest + linkSuffix), Logger::Info);
			result[index] = { mainDest, size, Image::SaveResult::AlreadyExistsDisk };
			continue;
		}

		QString mainPath;
		for (const QString &name : qAsConst(workFiles)) {
			const QString source = workDir.filePath(name);
			const QString dest = destination(name);
			const bool isMain = name == processedName;

			// Never remove a late arrival when overwrite is disabled, including a retained original.
			const bool isSidecar = !isMain && name.endsWith(".xmp");
			if (isSidecar && m_profile->getSettings()->value("Save/MetadataExiftoolSidecarNoExtension", false).toBool()) {
				const auto extensions = m_profile->getSettings()->value("Save/MetadataExiftoolExtensions", "jpg jpeg png gif mp4").toString().split(' ', Qt::SkipEmptyParts);
				if (hasSharedSidecar(mainDest, extensions)) {
					log(QStringLiteral("Skipping shared sidecar for `%1`").arg(mainDest), Logger::Warning);
					metadataOk = false;
					continue;
				}
			}
			const bool replace = (isMain ? replaceMain : isSidecar) && QFile::exists(dest);
			if (replace && !QFile::remove(dest)) {
				log(QStringLiteral("Could not overwrite existing file `%1`").arg(dest), Logger::Error);
				if (isMain) {
					break;
				}
				metadataOk = false;
				continue;
			}

			bool ok;
			if (isMain && link) {
				ok = QFile::link(firstMainPath, dest + linkSuffix);
			} else {
				ok = last && workDir.autoRemove() ? QFile(source).rename(dest) : QFile::copy(source, dest);
			}
			if (!ok) {
				log(QStringLiteral("Error saving `%1` to `%2`").arg(source, dest), Logger::Error);
				if (replace) {
					workDir.setAutoRemove(false);
				}
				if (isMain) {
					break;
				}
				if (isSidecar) {
					metadataOk = false;
				}
			} else if (isMain) {
				mainPath = dest;
			}
		}

		if (mainPath.isEmpty()) {
			continue;
		}
		if (firstMainPath.isEmpty()) {
			firstMainPath = mainPath;
		}

		result[index] = { m_image->postSaveProcessed(mainPath, size, saveResult, m_addMd5, m_startCommands, m_count), size, saveResult };
	}

	return result;
}
