#ifndef FFMPEG_H
#define FFMPEG_H

#include <QString>


class FFmpeg
{
	public:
		/**
		 * Get the version of FFmpeg.
		 *
		 * @param msecs The duration to wait in milliseconds for the version command to run.
		 * @return The version number found, with basic parsing done (ex: "4.4.3").
		 */
		static QString version(int msecs = 30000);

		/**
		 * Convert a file to a different format.
		 *
		 * @param file The file to convert.
		 * @param extension The target extension (ex: "mp4").
		 * @param overwrite Whether to overwrite the target file if it already exists.
		 * @param deleteOriginal Whether to delete the original file on success.
		 * @param msecs The duration to wait in milliseconds for the command to run.
		 * @return The destination file path on success, the original file path on error.
		 */
		static QString convert(const QString &file, const QString &extension, bool overwrite = true, bool deleteOriginal = true, int msecs = 30000);

		/**
		 * Remux a file to a different format, copying the streams.
		 *
		 * @param file The file to remux.
		 * @param extension The target extension (ex: "mp4").
		 * @param overwrite Whether to overwrite the target file if it already exists.
		 * @param deleteOriginal Whether to delete the original file on success.
		 * @param msecs The timeout in milliseconds for each attempt.
		 * @param convertOnFailure Try converting the original file if FFmpeg fails to copy the streams.
		 * @return The destination file path on success, the original file path on error.
		 */
		static QString remux(const QString &file, const QString &extension, bool overwrite = true, bool deleteOriginal = true, int msecs = 30000, bool convertOnFailure = false);

		/**
		 * Convert a ugoira ZIP file to a different format.
		 *
		 * @param file The file to remux.
		 * @param frameInformation A list of (frameFile, delay) tuples representing each frame in this ugoira ZIP file.
		 * @param extension The target extension (ex: "gif").
		 * @param overwrite Whether to overwrite the target file if it already exists.
		 * @param deleteOriginal Whether to delete the original file on success.
		 * @param msecs The duration to wait in milliseconds for the command to run.
		 * @return The destination file path on success if the original was deleted, the original file path otherwise.
		 */
		static QString convertUgoira(const QString &file, const QList<QPair<QString, int>> &frameInformation, const QString &extension, bool overwrite = true, bool deleteOriginal = true, int msecs = 30000);

		/**
		 * Get the video codec of the given file using FFprobe.
		 *
		 * @param file The file to check.
		 * @return The video codec used in the first stream of the file (ex: "vp8").
		 */
		static QString getVideoCodec(const QString &file, int msecs = 30000);

	protected:
		static bool executeConvert(const QString &file, const QString &destination, bool deleteOriginal, const QStringList &params, int msecs = 30000, bool canRetry = false);
		static bool execute(const QStringList &params, int msecs, QString &standardError);
		static QString probe(const QStringList &params, int msecs = 30000);
};

#endif // FFMPEG_H
