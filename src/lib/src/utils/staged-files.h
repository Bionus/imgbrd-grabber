#ifndef STAGED_FILES_H
#define STAGED_FILES_H

#include <QList>
#include <QString>
#include <functional>


class QTemporaryDir;

// Finish and verify all transfers before publishing the first file.
class StagedFiles
{
	public:
		enum class Overwrite
		{
			Never,
			Empty,
			Always,
		};

		explicit StagedFiles(QTemporaryDir &directory);
		~StagedFiles();
		bool prepare(const QString &source, const QString &target, Overwrite overwrite);
		bool commit(const std::function<bool()> &canCommit = {});
		bool published() const { return m_published; }

	private:
		Q_DISABLE_COPY(StagedFiles)

		struct File
		{
			QString source;
			QString target;
			QString temporary;
			QString digest;
			Overwrite overwrite;
		};
		bool failed(const File &file);

		QTemporaryDir &m_directory;
		QList<File> m_files;
		bool m_published = false;
};

#endif // STAGED_FILES_H
