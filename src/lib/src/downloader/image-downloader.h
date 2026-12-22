#ifndef IMAGE_DOWNLOADER_H
#define IMAGE_DOWNLOADER_H

#include <QList>
#include <QObject>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <functional>
#include "downloader/file-downloader.h"
#include "downloader/image-save-result.h"
#include "filename/filename.h"
#include "models/image.h"
#include "network/network-reply.h"


class Blacklist;
class Profile;

class ImageDownloader : public QObject
{
	Q_OBJECT

	public:
		ImageDownloader(Profile *profile, QSharedPointer<Image> img, QString filename, QString path, int count, bool addMd5, bool startCommands, QObject *parent = nullptr, bool loadTags = true, bool rotate = true, bool force = false, Image::Size size = Image::Size::Unknown, bool postSave = true, bool forceExisting = false);
		ImageDownloader(Profile *profile, QSharedPointer<Image> img, QStringList paths, int count, bool addMd5, bool startCommands, QObject *parent = nullptr, bool rotate = true, bool force = false, Image::Size size = Image::Size::Unknown, bool postSave = true, bool forceExisting = false);
		ImageDownloader(Profile *profile, QSharedPointer<Image> img, std::function<QString()> chooseDestination, QObject *parent);
		~ImageDownloader() override;
		bool isRunning() const;
		void setSize(Image::Size size);
		void setBlacklist(Blacklist *blacklist);

	public slots:
		void save();
		void abort();

	protected:
		int needExactTags(QSettings *settings) const;
		int metadataNeedExactTags(QSettings *settings) const;
		Image::Size currentSize() const;
		QList<ImageSaveResult> makeResult(const QStringList &paths, Image::SaveResult result) const;
		QList<ImageSaveResult> afterTemporarySave(Image::SaveResult saveResult);
		bool shouldUpdateMetadata(const QStringList &paths = {}) const;
		void fillMissingGallery(const QStringList &paths) const;
		QStringList metadataToUpdate(const QStringList &paths, bool *sidecarOnly = nullptr) const;

		enum class MetadataUpdate
		{
			Skipped,
			Written,
			Failed
		};

		MetadataUpdate updateExistingMetadata(const QStringList &paths);
		QList<ImageSaveResult> moveAndProcess(Image::SaveResult saveResult, bool &metadataOk);
		QList<ImageSaveResult> processAndMove(Image::SaveResult saveResult, bool &metadataOk);
		bool useTemporaryDirectory() const;

	signals:
		void downloadProgress(QSharedPointer<Image> img, qint64 v1, qint64 v2);
		void saved(QSharedPointer<Image> img, const QList<ImageSaveResult> &result);

	private slots:
		void loadedSave(Image::LoadTagsResult result);
		void loadImage(bool rateLimit = false);
		void downloadProgressImage(qint64 v1, qint64 v2);
		void writeError();
		void networkError(NetworkReply::NetworkError error, const QString &msg);
		void success();

	private:
		void registerExistingFiles(const QStringList &paths, bool retryUgoira = true) const;
		bool needsUgoiraConversion(const QString &path, QString *existingOutput = nullptr) const;
		bool shouldWriteUgoiraMetadata() const;
		bool processExistingFiles(QList<ImageSaveResult> &results, bool &metadataOk);
		ImageSaveResult retryUgoiraConversion(const QString &path);

		Profile *m_profile;
		Blacklist *m_blacklist = nullptr;
		QSharedPointer<Image> m_image;
		FileDownloader m_fileDownloader;
		Filename m_filename;
		QString m_path;
		bool m_loadTags;
		QStringList m_paths;
		QString m_temporaryPath;
		std::function<QString()> m_chooseDestination;
		int m_count;
		bool m_addMd5;
		bool m_startCommands;
		bool m_writeError;
		bool m_rotate;
		bool m_force;
		Image::Size m_size = Image::Size::Unknown;
		bool m_postSave;
		bool m_forceExisting;
		bool m_detailsOnlyForUpdate = false;

		NetworkReply *m_reply = nullptr;
		QUrl m_url;
		bool m_tryingSample = false;
};

#endif // IMAGE_DOWNLOADER_H
