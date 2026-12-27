#ifndef SIDECAR_REPAIR_H
#define SIDECAR_REPAIR_H

#include <QList>
#include <QMap>
#include <QMultiHash>
#include <QPromise>
#include <QStringList>


class QFileInfo;
class Profile;

// Keep the original spelling for file operations and compare names conservatively
// on platforms where the default filesystem ignores case.
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
	static constexpr auto SidecarCaseSensitivity = Qt::CaseInsensitive;
#else
	static constexpr auto SidecarCaseSensitivity = Qt::CaseSensitive;
#endif

struct SidecarRepair
{
	QString path;
	QString md5;
	bool updateExisting = false;
	QString renameFrom;

	enum class Result
	{
		Repaired,
		Skipped,
		Failed
	};
	Result repair(Profile *profile) const;
};

bool hasSharedSidecar(const QString &path, const QStringList &extensions);
bool needsSidecarRepair(const QFileInfo &sidecar, bool updateExisting = false);

// Check the selected files in sidecar path order so each directory is listed once.
void checkSidecarCandidates(QPromise<QList<SidecarRepair>> &promise, const QMap<QString, SidecarRepair> &candidates, bool omitExtension, const QStringList &extensions);

// A successful scan returns one list, possibly empty. An inaccessible folder produces no result.
void findSidecarsToRepair(QPromise<QList<SidecarRepair>> &promise, const QMultiHash<QString, QString> &files, const QString &folder, const QStringList &extensions, bool omitExtension, bool updateExisting = false);

#endif // SIDECAR_REPAIR_H
