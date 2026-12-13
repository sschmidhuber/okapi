#pragma once

#include <QDateTime>
#include <QString>

namespace okapi {

// Groups chat sessions into a time-based tree for the sidebar. The group
// label for a timestamp follows the common chat-app convention:
//   - Today
//   - Yesterday
//   - weekday name (e.g. Tuesday) for the last 5 days
//   - day + month name (e.g. "5 Oct") for older entries; those groups are
//     listed under their month ("September"), and months of earlier years
//     carry the year ("March 2025")
// Group keys sort chronologically descending (newest group first), matching
// the sidebar order.
class SessionGrouper {
public:
    // Stable key identifying the group a timestamp belongs to. Groups are
    // ordered by key descending (ISO-like keys sort chronologically).
    [[nodiscard]] static QString
    groupKey(const QDateTime &timestamp, const QDateTime &reference = QDateTime::currentDateTime());

    // Key of the month node the group is listed under ("month:2026-11"), or
    // an empty string for the groups that live directly below "Date"
    // ("today", "yesterday", the weekday groups, and every day of the
    // current month: a month node only exists once the month is over).
    [[nodiscard]] static QString
    parentGroupKey(const QString &key, const QDateTime &reference = QDateTime::currentDateTime());

    // Localized, user-facing label for a group key; \p reference decides
    // whether a month label needs the year (months of earlier years show it).
    // Returns the key itself for unknown keys.
    [[nodiscard]] static QString
    groupLabel(const QString &key, const QDateTime &reference = QDateTime::currentDateTime());
};

} // namespace okapi
