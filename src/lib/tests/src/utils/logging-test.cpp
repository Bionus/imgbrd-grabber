#include <QSignalSpy>
#include "logger.h"
#include "catch.h"
#include "utils/logging.h"


TEST_CASE("Logging")
{
	SECTION("Mask credentials in requests and redirects")
	{
		const QString message = "Redirecting `https://example.org/?tags=test tag&login=Alice Smith&api_key=abc%26xyz` to `https://user:pass@example.org/?user_id=12&APIKEY=abc==&page=2`";
		REQUIRE(redactCredentials(message) == "Redirecting `https://example.org/?tags=test tag&login=***&api_key=***` to `https://***@example.org/?user_id=***&APIKEY=***&page=2`");
		REQUIRE(redactCredentials("?key=a&password_hash=b&appkey=c&access_token=d&limit=5") == "?key=***&password_hash=***&appkey=***&access_token=***&limit=5");
		REQUIRE(redactCredentials("?tags=user:alice&monkey=cat&page=2") == "?tags=user:alice&monkey=cat&page=2");
	}

	SECTION("Mask headers and quoted credentials")
	{
		REQUIRE(redactCredentials("Authorization: Bearer abc\nCookie: a=1; b=2\nOK") == "Authorization: ***\nCookie: ***\nOK");
		REQUIRE(redactCredentials(R"({"refresh_token":"a&b","status":"ok"})") == R"({"refresh_token":***,"status":"ok"})");
	}

	SECTION("Apply the log setting before building clickable links")
	{
		Logger &logger = Logger::getInstance();
		QSignalSpy spy(&logger, &Logger::newLog);
		const QString message = "Loading `https://example.org/?api_key=test-secret`";
		logger.setAnonymizeLogs(true);
		logger.log(message);
		logger.setAnonymizeLogs(false);
		logger.log(message);

		REQUIRE(spy.size() == 2);
		const QString html = logToHtml(spy.first().first().toString());
		REQUIRE_FALSE(html.contains("test-secret"));
		REQUIRE(html.contains("href=\"https://example.org/?api_key=***\""));
		REQUIRE(spy.last().first().toString().endsWith(message));
	}

	SECTION("logToHtml")
	{
		SECTION("Basic usage")
		{
			REQUIRE(logToHtml("") == QString());
		}

		SECTION("Coloring")
		{
			REQUIRE(logToHtml("[12:34:56.123][Warning] test") == QString("<span style='color:darkgreen'>[12:34:56.123]</span><span style='color:orange'>[Warning] test</span>"));
		}

		SECTION("Escape HTML")
		{
			REQUIRE(logToHtml("<escape>") == QString("&lt;escape&gt;"));
			REQUIRE(logToHtml("test <escape>") == QString("test &lt;escape&gt;"));
			REQUIRE(logToHtml("<escape> test") == QString("&lt;escape&gt; test"));
		}

		SECTION("Links")
		{
			REQUIRE(logToHtml("`https://test.com`") == QString("<a href=\"https://test.com\">https://test.com</a>"));
			REQUIRE(logToHtml("test `https://test.com`") == QString("test <a href=\"https://test.com\">https://test.com</a>"));
			REQUIRE(logToHtml("`https://test.com` test") == QString("<a href=\"https://test.com\">https://test.com</a> test"));
			REQUIRE(logToHtml("`https://test.com?a=1&b=2`") == QString("<a href=\"https://test.com?a=1&b=2\">https://test.com?a=1&amp;b=2</a>"));
			REQUIRE(logToHtml("`https://test.com/hello%20world`") == QString("<a href=\"https://test.com/hello%20world\">https://test.com/hello%20world</a>"));
		}
	}
}
