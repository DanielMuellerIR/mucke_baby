#pragma once
#include <QRegularExpression>
#include <QString>
#include <cmath>

namespace Mucke {
inline bool stationIDIsValid(const QString &id) {
    static const QRegularExpression uuid(QStringLiteral("\\A[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}\\z"));
    return uuid.match(id).hasMatch();
}

inline bool volumeIsValid(double percent) {
    return std::isfinite(percent) && percent >= 0 && percent <= 100;
}
}
