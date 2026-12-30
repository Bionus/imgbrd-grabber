#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QScopedPointer>
#include <QSettings>
#include <QTemporaryDir>
#include "models/profile.h"
#include "catch.h"
#include "source-helpers.h"


TEST_CASE("Profile")
{
	QList<QDateTime> dates
	{
		QDateTime(QDate(2016, 9, 1), QTime(9, 23, 17)),
		QDateTime(QDate(2016, 10, 1), QTime(12, 23, 17)),
		QDateTime(QDate(2016, 7, 1), QTime(9, 12, 17))
	};

	QFile::remove("tests/resources/favorites.json");
	QFile f1("tests/resources/favorites.txt");
	f1.open(QFile::WriteOnly | QFile::Text);
	f1.write(Favorite("tag_1", 20, dates[0]).toString().toUtf8() + "\r\n");
	f1.write(Favorite("tag_2", 100, dates[1]).toString().toUtf8() + "\r\n");
	f1.close();

	QFile f2("tests/resources/md5s.txt");
	f2.open(QFile::WriteOnly | QFile::Text);
	f2.write(QString("5a105e8b9d40e1329780d62ea2265d8atests/resources/image_1x1.png\r\n").toUtf8());
	f2.write(QString("ad0234829205b9033196ba818f7a872btests/resources/image_1x1.png\r\n").toUtf8());
	f2.close();

	const QScopedPointer<Profile> profile(makeProfile(false));

	SECTION("ConstructorEmpty")
	{
		Profile newProfile;

		REQUIRE(newProfile.getPath() == QString());
		REQUIRE(newProfile.getSettings() == nullptr);
		REQUIRE(newProfile.getFavorites().isEmpty());
		REQUIRE(newProfile.getKeptForLater().isEmpty());
	}

	SECTION("ConstructorPath")
	{
		REQUIRE(profile->getPath() == QString("tests/resources"));
		REQUIRE(profile->getSettings() != nullptr);
	}

	SECTION("LoadFavorites")
	{
		QList<Favorite> &favs = profile->getFavorites();

		REQUIRE(favs.count() == 2);
		REQUIRE(favs[0].getName() == QString("tag_1"));
		REQUIRE(favs[0].getNote() == 20);
		REQUIRE(favs[0].getLastViewed() == dates[0]);
		REQUIRE(favs[1].getName() == QString("tag_2"));
		REQUIRE(favs[1].getNote() == 100);
		REQUIRE(favs[1].getLastViewed() == dates[1]);
	}

	SECTION("AddFavorite")
	{
		Favorite fav("tag_3", 70, dates[2]);
		profile->addFavorite(fav);
		profile->sync();

		QFile f("tests/resources/favorites.json");
		f.open(QFile::ReadOnly | QFile::Text);
		QJsonObject json = QJsonDocument::fromJson(f.readAll()).object();
		QJsonArray lines = json["favorites"].toArray();
		f.close();

		REQUIRE(lines.count() == 3);
		REQUIRE(lines[0].toObject().value("tag").toString() == QString("tag_1"));
		REQUIRE(lines[1].toObject().value("tag").toString() == QString("tag_2"));
		REQUIRE(lines[2].toObject().value("tag").toString() == QString("tag_3"));
	}

	SECTION("RemoveFavorite")
	{
		profile->removeFavorite(Favorite("tag_1", 20, dates[0]));
		profile->sync();

		QFile f("tests/resources/favorites.json");
		f.open(QFile::ReadOnly | QFile::Text);
		QJsonObject json = QJsonDocument::fromJson(f.readAll()).object();
		QJsonArray lines = json["favorites"].toArray();
		f.close();

		REQUIRE(lines.count() == 1);
		REQUIRE(lines[0].toObject().value("tag").toString() == QString("tag_2"));
	}

	SECTION("Temporary path")
	{
		const QString tempPath = profile->tempPath();

		REQUIRE(QDir(tempPath).exists());
		REQUIRE(tempPath.contains("Grabber"));
	}

	SECTION("Purge temporary files")
	{
		QTemporaryDir temp;
		REQUIRE(temp.isValid());
		profile->getSettings()->setValue("tempPathOverride", temp.path());
		const auto resetTempPath = qScopeGuard([&] { profile->getSettings()->remove("tempPathOverride"); });

		const QString file = temp.filePath("download.tmp");
		const QString workDir = GENERATE("grabber-save-abc123", "grabber-ugoira-abc123", "grabber-metadata-abc123");
		const QString workFile = temp.filePath(workDir + "/image.jpg");
		const QString otherFile = temp.filePath("save-photos/image.jpg");
		REQUIRE(QDir(temp.path()).mkdir(workDir));
		REQUIRE(QDir(temp.path()).mkdir("save-photos"));
		for (const QString &path : { file, workFile, otherFile }) {
			QFile output(path);
			REQUIRE(output.open(QFile::WriteOnly));
			REQUIRE(output.write("test") == 4);
		}

		// A negative age makes entries created just now old enough to be purged
		const int keep = 60 * 60;
		const int purge = -60 * 60;

		profile->purgeTemp(keep, keep);
		REQUIRE(QFile::exists(file));
		REQUIRE(QFile::exists(workFile));

		// Files and work directories have separate age limits.
		profile->purgeTemp(purge, keep);
		REQUIRE(!QFile::exists(file));
		REQUIRE(QFile::exists(workFile));

		profile->purgeTemp(keep, purge);
		REQUIRE(!QFile::exists(temp.filePath(workDir)));
		REQUIRE(QFile::exists(otherFile));
	}

	#ifndef Q_OS_WIN
		SECTION("RemoveFavoriteThumb")
		{
			Favorite fav("tag_1", 20, dates[0]);

			QDir(profile->getPath()).mkdir("thumb");
			QFile thumb(profile->getPath() + "/thumbs/" + fav.getName(true) + ".png");
			thumb.open(QFile::WriteOnly | QFile::Truncate);
			thumb.write(QString("test").toUtf8());
			thumb.close();

			REQUIRE(thumb.exists());
			profile->removeFavorite(fav);
			REQUIRE(!thumb.exists());
		}
	#endif
}
