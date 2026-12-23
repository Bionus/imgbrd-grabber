#include <QCheckBox>
#include <QFile>
#include <QScopeGuard>
#include <QScopedPointer>
#include <QSettings>
#include "catch.h"
#include "functions.h"
#include "logger.h"
#include "models/profile.h"
#include "settings/options-window.h"
#include "source-helpers.h"


TEST_CASE("Saving log privacy masks command logs and fatal errors immediately")
{
	setupSource("Danbooru (2.0)");
	setupSite("Danbooru (2.0)", "danbooru.donmai.us");
	const QScopedPointer<Profile> profile(makeProfile());
	Logger &logger = Logger::getInstance();
	const auto restore = qScopeGuard([&logger]() {
		logger.setExitOnError(false);
		logger.setAnonymizeLogs(false);
	});

	QWidget parent;
	OptionsWindow options(profile.data(), &parent);
	auto *hide = options.findChild<QCheckBox*>("checkAnonymizeLogs");
	REQUIRE(hide != nullptr);
	REQUIRE_FALSE(hide->isChecked());
	hide->setChecked(true);
	options.save();
	REQUIRE(profile->getSettings()->value("anonymizeLogs").toBool());

	const QString command = "fetch https://example.org/?api_key=example&page=2";
	logger.logCommand(command);
	QFile file(savePath("commands.log", false, true));
	REQUIRE(file.open(QIODevice::ReadOnly));
	REQUIRE(file.readAll().trimmed().endsWith("fetch https://example.org/?api_key=***&page=2"));

	logger.setExitOnError(true);
	REQUIRE_THROWS_WITH(logger.log(command, Logger::Error), "fetch https://example.org/?api_key=***&page=2");
}
