#include <QBuffer>
#include "catch.h"
#include "utils/webp.h"


TEST_CASE("WebP frame delays")
{
	// Two frame headers and an odd-sized, padded chunk. The flags after the
	// durations must survive the update, as must the non-frame chunk.
	const QByteArray prefix = "RIFF" + QByteArray::fromHex("3e000000") + "WEBPJUNK" + QByteArray::fromHex("01000000ff00");
	const QByteArray frame = "ANMF" + QByteArray::fromHex("10000000") + QByteArray(12, '\0');
	QByteArray data = prefix + frame + QByteArray::fromHex("28000001") + frame + QByteArray::fromHex("28000002");
	QBuffer webp(&data);
	REQUIRE(webp.open(QIODevice::ReadWrite));

	SECTION("Restore exact delays including the last frame")
	{
		REQUIRE(setWebpFrameDelays(webp, { 33, 300 }, 40));
		REQUIRE(data == prefix + frame + QByteArray::fromHex("21000001") + frame + QByteArray::fromHex("2c010002"));
	}

	SECTION("Combine delays when the encoder merges identical frames")
	{
		data[prefix.size() + frame.size()] = 80;
		REQUIRE(setWebpFrameDelays(webp, { 33, 17, 120 }, 40));
		REQUIRE(data == prefix + frame + QByteArray::fromHex("32000001") + frame + QByteArray::fromHex("78000002"));
	}

	SECTION("Reject incomplete or inconsistent output")
	{
		const auto delays = GENERATE(QList<int> { 40 }, QList<int> { 40, 40, 40 }, QList<int> { 40, -1 }, QList<int> { 40, 0x1000000 });
		REQUIRE_FALSE(setWebpFrameDelays(webp, delays, 40));
	}

	SECTION("Reject a chunk extending past the end of the file")
	{
		data[prefix.size() + 4] = 64;
		REQUIRE_FALSE(setWebpFrameDelays(webp, { 40, 40 }, 40));
	}

	SECTION("Leave a still image unchanged when all frames are identical")
	{
		const QByteArray still = "RIFF" + QByteArray::fromHex("0e000000") + "WEBPVP8L" + QByteArray::fromHex("020000002f00");
		data = still;
		REQUIRE(setWebpFrameDelays(webp, { 33, 17 }, 40));
		REQUIRE(webp.data() == still);
	}
}
