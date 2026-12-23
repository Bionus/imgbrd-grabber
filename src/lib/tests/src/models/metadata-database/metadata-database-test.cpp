#include <QDateTime>
#include <QFile>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include "models/metadata-database/metadata-database.h"
#include "catch.h"
#include "raii-helpers.h"


static MetadataDatabaseEntry makeEntry(const QString &md5, const QString &website, const QString &id, const QStringList &artists, const QStringList &generals)
{
	MetadataDatabaseEntry entry;
	entry.md5 = md5;
	entry.website = website;
	entry.id = id;
	entry.rating = "general";
	if (!artists.isEmpty()) {
		entry.tags.insert("artist", artists);
	}
	if (!generals.isEmpty()) {
		entry.tags.insert("general", generals);
	}
	entry.allTags = artists + generals;
	return entry;
}


TEST_CASE("Metadata database handles unavailable storage")
{
	QTemporaryDir directory;
	REQUIRE(directory.isValid());
	const QString path = directory.filePath("metadata.sqlite");
	const auto entry = makeEntry("6533cf0248229ac131607dcef46a74dd", "example.org", "42", {}, {});
	GalleryMetadata gallery;
	gallery.id = "10";
	gallery.position = 2;

	SECTION("A missing parent directory prevents reading and deleting")
	{
		MetadataDatabase database(directory.filePath("missing/database.sqlite"));
		REQUIRE(database.count() == -1);
		REQUIRE_FALSE(database.isLoaded());
		REQUIRE_FALSE(database.remove(entry.md5));
		REQUIRE(database.md5ForPost(entry.website, entry.id, gallery).isEmpty());
		REQUIRE_FALSE(database.fillMissingGallery(entry.md5, entry.website, entry.id, gallery));
	}

	SECTION("An invalid database is left untouched")
	{
		QFile file(path);
		REQUIRE(file.open(QIODevice::WriteOnly));
		const QByteArray bytes(200, 'x');
		REQUIRE(file.write(bytes) == bytes.size());
		file.close();

		MetadataDatabase database(path);
		REQUIRE_FALSE(database.load());
		REQUIRE_FALSE(database.isLoaded());
		REQUIRE(file.open(QIODevice::ReadOnly));
		REQUIRE(file.readAll() == bytes);
	}

	SECTION("An incompatible schema cannot be migrated or indexed")
	{
		const auto schema = GENERATE("CREATE VIEW metadata AS SELECT 1 AS id", "CREATE TABLE metadata (id INTEGER)");
		const QString connection = "legacy metadata";
		{
			auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
			db.setDatabaseName(path);
			REQUIRE(db.open());
			REQUIRE(QSqlQuery(db).exec(schema));
		}
		QSqlDatabase::removeDatabase(connection);

		MetadataDatabase database(path);
		REQUIRE_FALSE(database.load());
		REQUIRE_FALSE(database.isLoaded());
	}

	SECTION("Queries fail safely if the schema disappears after opening")
	{
		MetadataDatabase database(path);
		REQUIRE(database.save(entry));
		REQUIRE(database.isLoaded());
		auto other = entry;
		other.id = "43";
		REQUIRE(entry != other);
		QSqlQuery query(QSqlDatabase::database("Metadata database - " + path));
		REQUIRE(query.exec("DROP TABLE metadata"));

		REQUIRE_FALSE(database.save(other));
		REQUIRE(database.get(entry.md5).isEmpty());
		REQUIRE_FALSE(database.exists(entry.website, entry.id));
		REQUIRE(database.md5ForPost(entry.website, entry.id, gallery).isEmpty());
		REQUIRE_FALSE(database.fillMissingGallery(entry.md5, entry.website, entry.id, gallery));
		REQUIRE_FALSE(database.remove(entry.md5));
		REQUIRE(database.count() == -1);
	}
}


TEST_CASE("MetadataDatabase")
{
	FileDeleter fileDeleter("tests/resources/metadata-test.sqlite", true);

	const QString md5 = "6533cf0248229ac131607dcef46a74dd";
	const MetadataDatabaseEntry danbooru = makeEntry(md5, "danbooru.donmai.us", "4204575", { "artist 1" }, { "tag 1", "tag_2", "1girl" });
	const MetadataDatabaseEntry gelbooru = makeEntry(md5, "gelbooru.com", "5680029", { "artist 1" }, { "tag 3" });
	const MetadataDatabaseEntry other = makeEntry("ad0234829205b9033196ba818f7a872b", "gelbooru.com", "123", {}, { "tag 4" });

	{
		MetadataDatabase init("tests/resources/metadata-test.sqlite");
		REQUIRE(init.save(danbooru));
		REQUIRE(init.save(gelbooru));
		REQUIRE(init.save(other));
	}

	SECTION("It can count the number of entries")
	{
		MetadataDatabase database("tests/resources/metadata-test.sqlite");
		REQUIRE(database.count() == 3);
	}

	SECTION("It returns all the sources of a file in insertion order")
	{
		MetadataDatabase database("tests/resources/metadata-test.sqlite");
		const QList<MetadataDatabaseEntry> entries = database.get(md5);

		REQUIRE(entries.count() == 2);
		REQUIRE(entries[0] == danbooru);
		REQUIRE(entries[1] == gelbooru);
		REQUIRE(entries[0].tags.value("general") == QStringList({ "tag 1", "tag_2", "1girl" }));
		REQUIRE(entries[0].updatedAt.isValid());
	}

	SECTION("It can check if a post was already stored")
	{
		MetadataDatabase database("tests/resources/metadata-test.sqlite");
		REQUIRE(database.exists("danbooru.donmai.us", "4204575"));
		REQUIRE(database.exists("gelbooru.com", "123"));
		REQUIRE(!database.exists("danbooru.donmai.us", "5680029"));
		REQUIRE(!database.exists("tbib.org", "4204575"));
		REQUIRE(!database.exists("", ""));

		// The file of a post can be replaced by another one
		REQUIRE(!database.exists("danbooru.donmai.us", "4204575", "00000000000000000000000000000000"));
	}

	SECTION("Only an unambiguous post and gallery page identify a file")
	{
		MetadataDatabase database("tests/resources/metadata-test.sqlite");
		REQUIRE(database.md5ForPost(danbooru.website, danbooru.id, {}) == md5);
		REQUIRE(database.md5ForPost(gelbooru.website, danbooru.id, {}).isEmpty());
		REQUIRE(database.md5ForPost(danbooru.website, other.id, {}).isEmpty());
		GalleryMetadata single { danbooru.id, {}, {}, 1, 1 };
		REQUIRE(database.md5ForPost(danbooru.website, danbooru.id, single) == md5);
		single.count = 2;
		REQUIRE(database.md5ForPost(danbooru.website, danbooru.id, single).isEmpty());

		auto page = danbooru;
		page.gallery = { "42", "Album", {}, 1, 2 };
		REQUIRE(database.save(page));
		REQUIRE(database.md5ForPost(page.website, page.id, {}).isEmpty());
		const auto first = page.gallery;
		page.gallery.position = 2;
		REQUIRE(database.md5ForPost(page.website, page.id, page.gallery).isEmpty());
		page.md5 = other.md5;
		REQUIRE(database.save(page));
		REQUIRE(database.md5ForPost(page.website, page.id, first) == md5);
		REQUIRE(database.md5ForPost(page.website, page.id, page.gallery) == other.md5);

		auto missing = page.gallery;
		missing.position = 0;
		REQUIRE(database.md5ForPost(page.website, page.id, missing).isEmpty());
		auto different = page.gallery;
		different.id = "43";
		REQUIRE(database.md5ForPost(page.website, page.id, different).isEmpty());

		page.md5 = "00000000000000000000000000000000";
		REQUIRE(database.save(page));
		REQUIRE(database.md5ForPost(page.website, page.id, page.gallery).isEmpty());
		page.md5 = "invalid";
		page.id = "1234";
		REQUIRE(database.save(page));
		REQUIRE(database.md5ForPost(page.website, page.id, page.gallery).isEmpty());
	}

	SECTION("It returns nothing for unknown files")
	{
		MetadataDatabase database("tests/resources/metadata-test.sqlite");
		REQUIRE(database.get("00000000000000000000000000000000").isEmpty());
		REQUIRE(database.get("").isEmpty());
	}

	SECTION("Saving an existing source updates it in place")
	{
		MetadataDatabase database("tests/resources/metadata-test.sqlite");

		MetadataDatabaseEntry updated = danbooru;
		updated.rating = "sensitive";
		updated.tags.insert("general", { "new tag" });
		updated.allTags = QStringList { "artist 1", "new tag" };
		REQUIRE(database.save(updated));

		const QList<MetadataDatabaseEntry> entries = database.get(md5);
		REQUIRE(database.count() == 3);
		REQUIRE(entries.count() == 2);
		REQUIRE(entries[0] == updated);
		REQUIRE(entries[1] == gelbooru);
	}

	SECTION("It stores the post date")
	{
		MetadataDatabase database("tests/resources/metadata-test.sqlite");
		const QDateTime date(QDate(2024, 1, 2), QTime(3, 4, 5, 678), Qt::UTC);

		MetadataDatabaseEntry dated = danbooru;
		dated.date = date;
		REQUIRE(database.save(dated));
		REQUIRE(database.get(md5)[0].date == date);
		REQUIRE(!database.get(md5)[1].date.isValid());

		// Saving the same post without a date keeps the known one
		REQUIRE(database.save(danbooru));
		REQUIRE(database.get(md5)[0].date == date);
	}

	SECTION("Gallery data belongs to one post and retains the source calendar date")
	{
		MetadataDatabase database("tests/resources/metadata-test.sqlite");
		auto page = danbooru;
		page.gallery = { "9007199254740993", "Album", QDateTime::fromString("2025-01-01T00:15:00.123+09:00", Qt::ISODateWithMs), 3, 12 };
		REQUIRE(database.save(page));
		const auto entries = database.get(md5);
		REQUIRE(entries[0] == page);
		REQUIRE(entries[0].gallery.date.toString(Qt::ISODateWithMs) == "2025-01-01T00:15:00.123+09:00");
		REQUIRE(entries[1].gallery.isEmpty());

		REQUIRE(database.save(danbooru));
		REQUIRE(database.get(md5)[0].gallery == page.gallery);
		auto partial = danbooru;
		partial.gallery.count = 13;
		REQUIRE(database.save(partial));
		page.gallery.count = 13;
		REQUIRE(database.get(md5)[0].gallery == page.gallery);

		// Moving to another gallery must not carry over the first one's date or position.
		partial.gallery.id = "789";
		REQUIRE(database.save(partial));
		REQUIRE(database.get(md5)[0].gallery == partial.gallery);
	}

	SECTION("An otherwise skipped post only fills missing fields for the matching gallery")
	{
		MetadataDatabase database("tests/resources/metadata-test.sqlite");
		auto stored = danbooru;
		stored.gallery.id = "42";
		stored.gallery.name = "Original";
		stored.updatedAt = QDateTime::fromString("2020-05-01T00:00:00Z", Qt::ISODate);
		REQUIRE(database.save(stored));
		GalleryMetadata found { "43", "Other", stored.updatedAt, 2, 5 };
		REQUIRE_FALSE(database.fillMissingGallery(md5, stored.website, stored.id, found));
		found.id = "42";
		REQUIRE_FALSE(database.fillMissingGallery(other.md5, stored.website, stored.id, found));
		REQUIRE_FALSE(database.fillMissingGallery(md5, gelbooru.website, stored.id, found));
		REQUIRE_FALSE(database.fillMissingGallery(md5, stored.website, "123", found));
		REQUIRE(database.fillMissingGallery(md5, stored.website, stored.id, found));
		REQUIRE_FALSE(database.fillMissingGallery(md5, stored.website, stored.id, found));
		const auto entries = database.get(md5);
		stored.gallery.fillMissing(found);
		REQUIRE(entries[0] == stored);
		REQUIRE(entries[0].gallery.name == "Original");
		REQUIRE(entries[0].gallery.position == 2);
		REQUIRE(entries[0].updatedAt == stored.updatedAt);
		REQUIRE(entries[1] == gelbooru);
		REQUIRE(database.count() == 3);
	}

	SECTION("It adds the missing columns to databases created by older versions")
	{
		const QString oldPath = "tests/resources/metadata-old-test.sqlite";
		FileDeleter oldDeleter(oldPath, true);
		{
			QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "metadata-old-test");
			db.setDatabaseName(oldPath);
			REQUIRE(db.open());
			QSqlQuery query(db);
			REQUIRE(query.exec("CREATE TABLE metadata (id INTEGER PRIMARY KEY AUTOINCREMENT, md5 CHAR(32) NOT NULL, website TEXT NOT NULL, website_name TEXT, item TEXT NOT NULL, rating TEXT, \"artist\" TEXT, \"copyright\" TEXT, \"character\" TEXT, \"model\" TEXT, \"species\" TEXT, \"meta\" TEXT, \"general\" TEXT, tags TEXT, updated_at TEXT, UNIQUE(md5, website, item))"));
			REQUIRE(query.exec("INSERT INTO metadata (md5, website, item, tags) VALUES ('" + md5 + "', 'tbib.org', '8945870', '[\"tag 5\"]')"));
			query.finish();
			db.close();
		}
		QSqlDatabase::removeDatabase("metadata-old-test");

		MetadataDatabase database(oldPath);
		QList<MetadataDatabaseEntry> entries = database.get(md5);
		REQUIRE(entries.count() == 1);
		REQUIRE(entries[0].allTags == QStringList("tag 5"));
		REQUIRE(!entries[0].date.isValid());
		REQUIRE(entries[0].gallery.isEmpty());

		const QDateTime date(QDate(2020, 5, 6), QTime(7, 8, 9), Qt::UTC);
		entries[0].date = date;
		entries[0].gallery = { "321", "Older database", date, 1, 4 };
		entries[0].tags.insert("lore", { "tag 6" });
		REQUIRE(database.save(entries[0]));
		REQUIRE(database.get(md5)[0].date == date);
		REQUIRE(database.get(md5)[0].gallery == entries[0].gallery);
		REQUIRE(database.get(md5)[0].tags.value("lore") == QStringList("tag 6"));
	}

	SECTION("It refuses entries without an identifier")
	{
		MetadataDatabase database("tests/resources/metadata-test.sqlite");
		REQUIRE(!database.save(makeEntry("", "danbooru.donmai.us", "1", {}, {})));
		REQUIRE(!database.save(makeEntry(md5, "", "1", {}, {})));
		REQUIRE(!database.save(makeEntry(md5, "danbooru.donmai.us", "", {}, {})));
		REQUIRE(database.count() == 3);
	}

	SECTION("Can remove a file using remove()")
	{
		MetadataDatabase database("tests/resources/metadata-test.sqlite");
		REQUIRE(database.remove(md5));
		REQUIRE(database.get(md5).isEmpty());
		REQUIRE(database.count() == 1);
	}
}
