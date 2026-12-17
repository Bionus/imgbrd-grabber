#include "webp.h"
#include <QIODevice>
#include <QtEndian>


bool setWebpFrameDelays(QIODevice &webp, const QList<int> &delays, int interval)
{
	const qint64 size = webp.size();
	const QByteArray header = webp.read(12);
	if (delays.isEmpty() || interval <= 0 || header.size() != 12 || !header.startsWith("RIFF") || !header.endsWith("WEBP")
		|| qFromLittleEndian<quint32>(header.constData() + 4) != size - 8) {
		return false;
	}

	// Walk top-level RIFF chunks only. An ANMF header stores its duration in three
	// little-endian bytes after the frame position and dimensions.
	// https://developers.google.com/speed/webp/docs/riff_container#anmf_chunk
	qsizetype frame = 0;
	bool still = false;
	for (qint64 offset = 12; offset < size; ) {
		if (!webp.seek(offset)) {
			return false;
		}
		const QByteArray chunk = webp.read(8);
		if (chunk.size() != 8) {
			return false;
		}
		const quint32 length = qFromLittleEndian<quint32>(chunk.constData() + 4);
		const qint64 durationOffset = offset + 8 + 12;
		offset += 8LL + length + (length % 2);
		if (offset > size) {
			return false;
		}
		if (chunk.startsWith("VP8 ") || chunk.startsWith("VP8L")) {
			still = true;
		}
		if (!chunk.startsWith("ANMF")) {
			continue;
		}
		if (length < 16 || !webp.seek(durationOffset)) {
			return false;
		}
		const QByteArray timing = webp.read(4);
		if (timing.size() != 4) {
			return false;
		}

		// libwebp can combine consecutive identical frames into one longer frame.
		const int encoded = qFromLittleEndian<quint32>(timing.constData()) & 0xFFFFFF;
		const int count = encoded / interval;
		if (count == 0 || encoded % interval != 0 || count > delays.size() - frame) {
			return false;
		}
		int duration = 0;
		for (int i = 0; i < count; ++i) {
			const int delay = delays[frame++];
			if (delay < 0 || delay > 0xFFFFFF - duration) {
				return false;
			}
			duration += delay;
		}
		if (duration != encoded) {
			char bytes[4];
			qToLittleEndian<quint32>(duration, bytes);
			if (!webp.seek(durationOffset) || webp.write(bytes, 3) != 3) {
				return false;
			}
		}
	}

	// A single frame (or an entirely static animation) has no ANMF chunks.
	return still ? frame == 0 : frame > 0 && frame == delays.size();
}
