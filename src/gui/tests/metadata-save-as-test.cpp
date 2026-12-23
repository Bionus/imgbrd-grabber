#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QScopeGuard>
#include <QScopedPointer>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include "catch.h"
#include "custom-network-access-manager.h"
#include "downloader/download-queue.h"
#include "functions.h"
#include "main-window.h"
#include "models/image.h"
#include "models/image-factory.h"
#include "models/metadata-database/metadata-database.h"
#include "models/profile.h"
#include "models/site.h"
#include "source-helpers.h"
#include "tabs/image-preview.h"
#include "viewer/viewer-window.h"


TEST_CASE("Save As from the preview and viewer")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");
	const QScopedPointer<Profile> profile(makeProfile());
	auto *site = profile->getSites().value("danbooru.donmai.us");
	REQUIRE(site != nullptr);
	QTemporaryDir directory;
	REQUIRE(directory.isValid());
	auto *settings = profile->getSettings();
	settings->setValue("start", "none");
	settings->setValue("source_1", "json");
	settings->setValue("tempPathOverride", directory.path());
	settings->setValue("Viewer/lastDir", directory.path());
	settings->setValue("Save/MetadataDatabase", true);
	site->loadConfig();
	const QString fixture = "tests/resources/image_1x1.png";
	const QString hash = getFileMd5(fixture);
	const QString source = directory.filePath("7331.png");
	const QString destination = directory.filePath("copy.png");
	QMap<QString, QString> details {
		{ "id", "7331" }, { "ext", "png" }, { "file_url", "https://example.org/source.png" }
	};

	MainWindow window(profile.data());
	window.init({}, {});
	// The settings dock restores the active save path and filename during init.
	settings->setValue("Save/path", directory.path());
	settings->setValue("Save/filename", "%id%.%ext%");
	const bool nativeDisabled = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
	QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
	const auto restore = qScopeGuard([&]() { QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDisabled); });
	bool cancel = false;
	QString suggested;
	QString error;
	QElapsedTimer elapsed;
	elapsed.start();
	QTimer timer;
	QObject::connect(&timer, &QTimer::timeout, &window, [&]() {
		auto *modal = QApplication::activeModalWidget();
		if (elapsed.elapsed() > 10000 && modal) {
			error = "Timed out waiting for Save As";
			modal->close();
			return;
		}
		if (auto *dialog = qobject_cast<QFileDialog*>(modal)) {
			suggested = dialog->selectedFiles().value(0);
			if (cancel) {
				dialog->reject();
				return;
			}
			dialog->setOption(QFileDialog::DontConfirmOverwrite);
			dialog->selectFile(destination);
			if (auto *name = dialog->findChild<QLineEdit*>("fileNameEdit")) {
				name->setText("copy.png");
			}
			static_cast<QDialog*>(dialog)->accept();
		} else if (auto *box = qobject_cast<QMessageBox*>(modal)) {
			error = box->text();
			box->reject();
		}
	});
	timer.start(10);

	SECTION("Viewer uses the verified local original and records metadata for the copy")
	{
		REQUIRE(QFile::copy(fixture, source));
		REQUIRE(QFile::copy("tests/resources/image_200x200.png", destination));
		details["md5"] = hash;
		const auto image = ImageFactory::build(site, details, profile.data());
		ViewerWindow viewer({ image }, image, site, profile.data(), &window, nullptr);
		REQUIRE(QDir::fromNativeSeparators(image->savePath()) == source);
		viewer.saveImageAs();
		REQUIRE(error.isEmpty());
		REQUIRE(getFileMd5(destination) == hash);
		REQUIRE(getFileMd5(source) == hash);
		REQUIRE(profile->metadataDatabase()->exists("danbooru.donmai.us", "7331", hash));
	}

	SECTION("Preview cancellation leaves a post without an MD5 untouched")
	{
		settings->setValue("Save/filename", "javascript:'preview.png'");
		const auto image = ImageFactory::build(site, details, profile.data());
		QWidget container;
		DownloadQueue queue(1);
		ImagePreview preview(image, &container, profile.data(), &queue, &window);
		QSignalSpy completed(image.data(), &Image::finishedLoadingTags);
		cancel = true;
		REQUIRE(QMetaObject::invokeMethod(&preview, "contextSaveImageAs"));
		REQUIRE_FALSE(completed.isEmpty());
		REQUIRE_FALSE(suggested.isEmpty());
		REQUIRE(image->md5().isEmpty());
		REQUIRE_FALSE(QFile::exists(destination));
	}

	SECTION("Cancel a thumbnail before or after its request starts")
	{
		const bool load = GENERATE(true, false);
		details["preview_url"] = "https://example.org/thumbnail.png";
		const auto image = ImageFactory::build(site, details, profile.data());
		QWidget container;
		DownloadQueue queue(1);
		ImagePreview preview(image, &container, profile.data(), &queue, &window);
		QSignalSpy completed(&preview, &ImagePreview::finished);
		if (load) {
			preview.load();
		}
		preview.abort();
		REQUIRE(completed.isEmpty());
	}

	SECTION("An empty format never opens the file picker")
	{
		settings->setValue("Save/filename", "");
		const auto image = ImageFactory::build(site, details, profile.data());
		QWidget container;
		DownloadQueue queue(1);
		ImagePreview preview(image, &container, profile.data(), &queue, &window);
		cancel = true;
		REQUIRE(QMetaObject::invokeMethod(&preview, "contextSaveImageAs"));
		REQUIRE(suggested.isEmpty());
		REQUIRE_FALSE(QFile::exists(destination));
	}

	SECTION("Closing the preview during Save As abandons the request")
	{
		const bool fetchingDetails = GENERATE(true, false);
		settings->setValue("Save/filename", fetchingDetails ? "javascript:'preview.png'" : "%md5%.%ext%");
		const auto image = ImageFactory::build(site, details, profile.data());
		QWidget container;
		DownloadQueue queue(1);
		QScopedPointer<ImagePreview> preview(new ImagePreview(image, &container, profile.data(), &queue, &window));
		QSignalSpy finished(&queue, &DownloadQueue::finished);
		cancel = true;
		if (fetchingDetails) {
			QTimer::singleShot(0, preview.data(), [&]() { preview.reset(); });
		} else {
			CustomNetworkAccessManager::NextFiles.enqueue(fixture);
		}
		REQUIRE(QMetaObject::invokeMethod(preview.data(), "contextSaveImageAs"));
		if (fetchingDetails) {
			REQUIRE(preview.isNull());
		} else {
			preview.reset();
			if (finished.isEmpty()) {
				REQUIRE(finished.wait(5000));
			}
		}
		REQUIRE(suggested.isEmpty());
		REQUIRE_FALSE(QFile::exists(destination));
	}

	SECTION("Preview asks for a destination before saving a known or computed filename")
	{
		const bool temporary = GENERATE(true, false);
		if (temporary) {
			settings->setValue("Save/filename", "%md5%.%ext%");
		}
		const auto image = ImageFactory::build(site, details, profile.data());
		QWidget container;
		DownloadQueue queue(1);
		ImagePreview preview(image, &container, profile.data(), &queue, &window);
		QSignalSpy finished(&queue, &DownloadQueue::finished);
		CustomNetworkAccessManager::NextFiles.enqueue(fixture);
		REQUIRE(QMetaObject::invokeMethod(&preview, "contextSaveImageAs"));
		// Only the MD5 format needs a download before opening the dialog.
		REQUIRE(suggested.isEmpty() == temporary);
		if (finished.isEmpty()) {
			REQUIRE(finished.wait(5000));
		}
		REQUIRE(error.isEmpty());
		REQUIRE(suggested.endsWith(temporary ? hash + ".png" : QString("7331.png")));
		REQUIRE(getFileMd5(destination) == hash);
	}
}
