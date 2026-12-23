#ifndef WEBP_H
#define WEBP_H

#include <QList>


class QIODevice;

// Restore the original delays after encoding frames at a uniform interval.
bool setWebpFrameDelays(QIODevice &webp, const QList<int> &delays, int interval);

#endif // WEBP_H
