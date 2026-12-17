#ifndef SIDECAR_REPAIR_H
#define SIDECAR_REPAIR_H

#include <QList>
#include <QMultiHash>
#include <QPromise>
#include <QStringList>


class Profile;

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

// A successful scan returns one list, possibly empty. An inaccessible folder produces no result.
void findMissingSidecars(QPromise<QList<MissingSidecar>> &promise, const QMultiHash<QString, QString> &files, const QString &folder, const QStringList &extensions, bool omitExtension);

#endif // SIDECAR_REPAIR_H
