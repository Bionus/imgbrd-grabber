#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QScopeGuard>
#include <QScopedPointer>
#include <QSemaphore>
#include <QSettings>
#include <QSharedPointer>
#include <QSpinBox>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>
#include "catch.h"
#include "external/exiftool.h"
#include "logger.h"
#include "main-window.h"
#include "models/metadata-database/metadata-database.h"
#include "models/profile.h"
#include "settings/options-window.h"
#include "source-helpers.h"


TEST_CASE("Metadata settings follow their prerequisites and preserve the legacy date option")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");
	const QScopedPointer<Profile> profile(makeProfile());
	REQUIRE_FALSE(profile->getSites().isEmpty());
	auto *settings = profile->getSettings();
	settings->setValue("Save/keepDate", false);
	settings->remove("Save/fileDate");
	QWidget parent;
	OptionsWindow options(profile.data(), &parent);
	auto *database = options.findChild<QCheckBox*>("checkMetadataDatabase");
	auto *update = options.findChild<QCheckBox*>("checkMetadataUpdateExisting");
	auto *refresh = options.findChild<QCheckBox*>("checkMetadataRefresh");
	auto *age = options.findChild<QSpinBox*>("spinMetadataRefreshMaxAge");
	auto *date = options.findChild<QComboBox*>("comboFileDate");
	auto *warning = options.findChild<QLabel*>("labelFileDateWarning");
	REQUIRE(database);
	REQUIRE(update);
	REQUIRE(refresh);
	REQUIRE(age);
	REQUIRE(date);
	REQUIRE(warning);
	REQUIRE(date->currentIndex() == 2);
	REQUIRE(warning->isHidden());
	date->setCurrentIndex(1);
	REQUIRE_FALSE(warning->isHidden());
	REQUIRE_FALSE(update->isEnabled());
	database->setChecked(true);
	REQUIRE(warning->isHidden());
	REQUIRE(update->isEnabled());
	REQUIRE_FALSE(refresh->isEnabled());
	update->setChecked(true);
	REQUIRE(refresh->isEnabled());
	REQUIRE_FALSE(age->isEnabled());
	refresh->setChecked(true);
	REQUIRE(age->isEnabled());
	age->setValue(12);
	database->setChecked(false);
	REQUIRE_FALSE(age->isEnabled());
	database->setChecked(true);
	options.save();

	REQUIRE(settings->value("Save/MetadataDatabase").toBool());
	REQUIRE(settings->value("Save/MetadataUpdateExisting").toBool());
	REQUIRE(settings->value("Save/MetadataRefresh").toBool());
	REQUIRE(settings->value("Save/MetadataRefreshMaxAge").toInt() == 12);
	REQUIRE(settings->value("Save/fileDate").toString() == "original");
	REQUIRE(settings->value("Save/keepDate").toBool());
}


TEST_CASE("Repair sidecars from the main window")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");
	const QScopedPointer<Profile> profile(makeProfile());
	REQUIRE_FALSE(profile->getSites().isEmpty());
	QTemporaryDir directory;
	REQUIRE(directory.isValid());
	auto *settings = profile->getSettings();
	settings->setValue("start", "none");
	settings->setValue("tempPathOverride", directory.path());
	MainWindow window(profile.data());
	window.init({}, {});
	settings->setValue("Save/path", directory.path());

	const bool nativeDisabled = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
	QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
	const auto restoreDialogs = qScopeGuard([&]() { QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDisabled); });
	QStringList messages;
	bool chooseFolder = true;
	bool cancelScan = false;
	bool scanCanceled = false;
	bool confirm = true;
	bool sawFolder = false;
	bool updateExisting = false;
	bool uncheckedOnOpen = false;
	bool defaultsToNo = false;
	constexpr int dialogTimeout = 15000;
	QElapsedTimer elapsed;
	elapsed.start();
	QTimer timer;
	QObject::connect(&timer, &QTimer::timeout, &window, [&]() {
		auto *dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
		if (!dialog) {
			return;
		}
		if (elapsed.elapsed() > dialogTimeout) {
			dialog->reject();
		} else if (cancelScan && qobject_cast<QProgressDialog*>(dialog)) {
			scanCanceled = true;
			dialog->reject();
		} else if (auto *box = qobject_cast<QMessageBox*>(dialog)) {
			messages.append(box->text());
			if (auto *button = box->button(confirm ? QMessageBox::Yes : QMessageBox::No)) {
				defaultsToNo = box->defaultButton() == box->button(QMessageBox::No);
				button->click();
			} else {
				box->accept();
			}
		} else if (auto *folder = dialog->findChild<QLineEdit*>("lineFolder")) {
			auto *checkbox = dialog->findChild<QCheckBox*>("checkUpdateExistingSidecars");
			uncheckedOnOpen = checkbox && !checkbox->isChecked() && dialog->windowTitle() == "Repair sidecars";
			if (checkbox) {
				checkbox->setChecked(updateExisting);
			}
			auto *start = dialog->findChild<QPushButton*>("buttonStart");
			const QString path = folder->text();
			folder->clear();
			sawFolder = start && !start->isEnabled();
			folder->setText(path);
			if (chooseFolder && sawFolder && start->isEnabled()) {
				start->click();
			} else {
				dialog->reject();
			}
		}
	});
	timer.start(5);

	SECTION("Explain which settings must be enabled")
	{
		window.repairSidecars();
		REQUIRE(messages.join("\n").contains("Only sidecar"));
	}

	settings->setValue("Save/MetadataDatabase", true);
	settings->setValue("Save/MetadataExiftoolSidecar", "only");
	settings->beginWriteArray("Save/MetadataExiftool");
	settings->setArrayIndex(0);
	settings->setValue("key", "XMP:Subject");
	settings->setValue("value", "%merged_all:separator=;%");
	settings->endArray();

	SECTION("Cancel before scanning")
	{
		chooseFolder = false;
		auto *action = window.findChild<QAction*>("actionRepairSidecars");
		REQUIRE(action != nullptr);
		REQUIRE(action->text() == "Repair sidecars");
		action->trigger();
		REQUIRE(sawFolder);
		REQUIRE(uncheckedOnOpen);
		REQUIRE(messages.isEmpty());
	}

	SECTION("Require files and metadata")
	{
		window.repairSidecars();
		REQUIRE(messages.join("\n").contains("Repair requires saved metadata"));
	}

	SECTION("Scan a folder with a registered image and saved metadata")
	{
		MetadataDatabaseEntry entry;
		entry.md5 = "1bc29b36f623ba82aaf6724fd3b16718";
		entry.website = "danbooru.donmai.us";
		entry.id = "123";
		entry.allTags = QStringList { "firsttag" };
		REQUIRE(profile->metadataDatabase()->save(entry));
		const QString file = directory.filePath("first.png");
		REQUIRE(QFile::copy("tests/resources/image_1x1.png", file));
		profile->addMd5(entry.md5, QDir::toNativeSeparators(file));
		const QString sidecar = Exiftool::sidecarPath(file, false);

		SECTION("Report an unreadable MD5 path column")
		{
			QSqlQuery query(QSqlDatabase::database("MD5 database - tests/resources/md5s.sqlite"));
			REQUIRE(query.exec("ALTER TABLE md5s RENAME COLUMN path TO unavailable"));
			window.repairSidecars();
			REQUIRE(messages.join("\n").contains("Could not read the MD5 list"));
		}

		SECTION("Cancel scanning before any repairs are offered")
		{
			// Keep the one-file scan queued until the dialog has been canceled.
			// Otherwise the worker can finish before the GUI handles the next event.
			auto *pool = QThreadPool::globalInstance();
			const int previousLimit = pool->maxThreadCount();
			const auto gate = QSharedPointer<QSemaphore>::create();
			const auto restorePool = qScopeGuard([&]() {
				gate->release();
				pool->setMaxThreadCount(previousLimit);
			});
			pool->setMaxThreadCount(1);
			pool->start([gate]() { gate->tryAcquire(1, dialogTimeout); });
			cancelScan = true;
			window.repairSidecars();
			REQUIRE(sawFolder);
			REQUIRE(scanCanceled);
			REQUIRE(messages.isEmpty());
			REQUIRE_FALSE(QFile::exists(sidecar));
		}

		SECTION("Explain inaccessible folders")
		{
			settings->setValue("Save/path", directory.filePath("missing"));
			window.repairSidecars();
			REQUIRE(messages.join("\n").contains("Could not access"));
		}

		SECTION("Leave non-empty sidecars alone")
		{
			REQUIRE(QFile::copy(file, sidecar));
			window.repairSidecars();
			REQUIRE(messages.join("\n").contains("No missing or empty sidecars"));
		}

		SECTION("Confirm a rename before moving an existing sidecar")
		{
			if (Exiftool::version().isEmpty()) {
				SKIP("Exiftool is not installed");
			}
			const QString alternate = Exiftool::sidecarPath(file, true);
			QFile old(alternate);
			REQUIRE(old.open(QFile::WriteOnly));
			REQUIRE(old.write("manual tags") == 11);
			old.close();
			confirm = false;
			window.repairSidecars();
			REQUIRE(messages.last().contains("rename up to 1 existing XMP"));
			REQUIRE(defaultsToNo);
			REQUIRE(QFile::exists(alternate));
			REQUIRE_FALSE(QFile::exists(sidecar));

			confirm = true;
			window.repairSidecars();
			REQUIRE(messages.last() == "Repaired: 1\nSkipped: 0\nFailed: 0");
			REQUIRE_FALSE(QFile::exists(alternate));
			QFile renamed(sidecar);
			REQUIRE(renamed.open(QFile::ReadOnly));
			REQUIRE(renamed.readAll() == "manual tags");
		}

		SECTION("Report an empty selection when updating existing sidecars")
		{
			updateExisting = true;
			settings->setValue("Save/MetadataExiftoolExtensions", "jpg");
			window.repairSidecars();
			REQUIRE(messages.join("\n").contains("No matching files"));
		}

		SECTION("Confirm before refreshing existing sidecars and creating missing ones")
		{
			if (Exiftool::version().isEmpty()) {
				SKIP("Exiftool is not installed");
			}
			settings->setValue("Save/MetadataUpdateExisting", false);
			window.repairSidecars();
			const auto readSidecar = [&]() {
				QFile xmp(sidecar);
				REQUIRE(xmp.open(QFile::ReadOnly));
				return xmp.readAll();
			};
			const auto original = readSidecar();
			REQUIRE(original.contains("firsttag"));
			entry.allTags = QStringList { "updatedtag" };
			REQUIRE(profile->metadataDatabase()->save(entry));
			REQUIRE(QDir(directory.path()).mkdir("nested"));
			const QString other = directory.filePath("nested/second.png");
			REQUIRE(QFile::copy(file, other));
			profile->addMd5(entry.md5, QDir::toNativeSeparators(other));
			const QString otherSidecar = Exiftool::sidecarPath(other, false);

			updateExisting = true;
			confirm = false;
			window.repairSidecars();
			REQUIRE(messages.last().contains("2 XMP"));
			REQUIRE(messages.last().contains("overwrite existing sidecars"));
			REQUIRE(defaultsToNo);
			REQUIRE(readSidecar() == original);
			REQUIRE_FALSE(QFile::exists(otherSidecar));

			confirm = true;
			window.repairSidecars();
			REQUIRE(uncheckedOnOpen);
			REQUIRE(messages.last() == "Repaired: 2\nSkipped: 0\nFailed: 0");
			REQUIRE(readSidecar().contains("updatedtag"));
			REQUIRE_FALSE(readSidecar().contains("firsttag"));
			REQUIRE(QFileInfo(otherSidecar).size() > 0);
			REQUIRE_FALSE(settings->value("Save/MetadataUpdateExisting").toBool());

			updateExisting = false;
			window.repairSidecars();
			REQUIRE(uncheckedOnOpen);
			REQUIRE(messages.last().contains("No missing or empty sidecars"));
		}

		#ifdef Q_OS_UNIX
			SECTION("Report a missing Exiftool before asking for confirmation")
			{
				const QByteArray path = qgetenv("PATH");
				const auto restore = qScopeGuard([&]() { qputenv("PATH", path); });
				REQUIRE(qputenv("PATH", directory.path().toUtf8()));
				window.repairSidecars();
				REQUIRE(messages.join("\n").contains("Could not start Exiftool"));
			}
		#endif

		SECTION("Only repair files after confirmation and report skipped entries")
		{
			if (Exiftool::version().isEmpty()) {
				SKIP("Exiftool is not installed");
			}
			const QString other = directory.filePath("other.png");
			REQUIRE(QFile::copy(file, other));
			entry.website = "removed.example";
			entry.md5 = "6533cf0248229ac131607dcef46a74dd";
			REQUIRE(profile->metadataDatabase()->save(entry));
			profile->addMd5(entry.md5, QDir::toNativeSeparators(other));
			const bool empty = GENERATE(true, false);
			if (empty) {
				REQUIRE(QFile(sidecar).open(QIODevice::WriteOnly));
			}
			confirm = false;
			window.repairSidecars();
			REQUIRE(messages.join("\n").contains("missing or empty XMP"));
			REQUIRE(QFile::exists(sidecar) == empty);
			REQUIRE(QFileInfo(sidecar).size() == 0);

			confirm = true;
			window.repairSidecars();
			REQUIRE(QFileInfo(sidecar).size() > 0);
			REQUIRE_FALSE(QFile::exists(Exiftool::sidecarPath(other, false)));
			REQUIRE_FALSE(messages.isEmpty());
			REQUIRE(messages.last() == "Repaired: 1\nSkipped: 1\nFailed: 0");
		}

		SECTION("Cancel after one repair and leave the remaining files untouched")
		{
			if (Exiftool::version().isEmpty()) {
				SKIP("Exiftool is not installed");
			}
			const QString other = directory.filePath("second.png");
			REQUIRE(QFile::copy(file, other));
			profile->addMd5(entry.md5, QDir::toNativeSeparators(other));
			QObject::connect(&Logger::getInstance(), &Logger::newLog, &window, [&window](const QString &message) {
				if (message.contains("Repaired sidecar file")) {
					for (auto *progress : window.findChildren<QProgressDialog*>()) {
						if (progress->labelText().contains("Repairing XMP files")) {
							progress->cancel();
						}
					}
				}
			});
			window.repairSidecars();
			REQUIRE(QFile::exists(sidecar) != QFile::exists(Exiftool::sidecarPath(other, false)));
			REQUIRE_FALSE(messages.isEmpty());
			REQUIRE(messages.last().startsWith("Repair canceled.\nRepaired: 1"));
		}

		SECTION("Report failures when the staging location stops being a directory")
		{
			if (Exiftool::version().isEmpty()) {
				SKIP("Exiftool is not installed");
			}
			settings->setValue("tempPathOverride", file);
			window.repairSidecars();
			REQUIRE_FALSE(QFile::exists(sidecar));
			REQUIRE_FALSE(messages.isEmpty());
			REQUIRE(messages.last() == "Repaired: 0\nSkipped: 0\nFailed: 1");
		}
	}
}
