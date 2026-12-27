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

struct MissingSidecar
{
	QString path;
	QString md5;

	enum class Result
	{
		Repaired,
		Skipped,
		Failed
	};
	Result repair(Profile *profile) const;
};

bool hasSharedSidecar(const QString &path, const QStringList &extensions);
bool needsSidecarRepair(const QFileInfo &sidecar);

// Check the selected files in sidecar path order so each directory is listed once.
void checkSidecarCandidates(QPromise<QList<MissingSidecar>> &promise, const QMap<QString, MissingSidecar> &candidates, bool omitExtension);

// A successful scan returns one list, possibly empty. An inaccessible folder produces no result.
void findMissingSidecars(QPromise<QList<MissingSidecar>> &promise, const QMultiHash<QString, QString> &files, const QString &folder, const QStringList &extensions, bool omitExtension);

#endif // SIDECAR_REPAIR_H
