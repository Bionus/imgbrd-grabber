#ifndef STAGED_METADATA_H
#define STAGED_METADATA_H

#include <QDateTime>
#include <QSaveFile>
#include <QTemporaryFile>


class QTemporaryDir;

// Prepare both outputs before replacing either original. Keep the working
// copies for recovery if a transfer or the final rename fails.
class StagedMetadata
{
	public:
		explicit StagedMetadata(QTemporaryDir &directory);
		~StagedMetadata();
		bool prepareMedia(const QString &source, const QString &target);
		bool prepareSidecar(const QString &source, const QString &target, bool replace);
		bool commit(bool &mediaReplaced);

	private:
		bool failed(const QString &source, const QString &target);

		QTemporaryDir &m_directory;
		QString m_mediaSource;
		QString m_sidecarSource;
		QString m_sidecarTarget;
		QString m_replacement;
		qint64 m_originalSize = 0;
		QDateTime m_originalModified;
		QSaveFile m_media;
		QTemporaryFile m_newSidecar;
};

#endif // STAGED_METADATA_H
