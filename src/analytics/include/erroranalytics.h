/*
 * Error analytics for klogg.
 *
 * This module is part of a klogg fork and is distributed under the terms of
 * the GNU General Public License v3 or later, like the rest of klogg.
 *
 * The log parsing and template extraction logic is a C++ port of the Loger
 * utility (MIT licensed).
 */

#pragma once

#include <QHash>
#include <QMetaType>
#include <QString>
#include <QVector>

#include <atomic>
#include <functional>

namespace klogg::analytics {

enum class GroupMode {
    Template = 0, // exception + crash site + origin + message template
    Site = 1,     // exception + crash site only
    Module = 2,   // exception + module
    Message = 3   // exception + normalized message
};

enum class LevelFilter {
    Errors = 0,        // error, critical, alert, emergency
    ErrorsAndWarnings, // + warning
    All                // everything, including info/debug/unknown
};

struct Options {
    GroupMode groupMode = GroupMode::Template;
    LevelFilter levels = LevelFilter::Errors;
    // Interpret timestamps without an explicit timezone as UTC.
    bool utc = true;
};

struct Sample {
    qint64 timestampMs = 0;
    QString level;
    QString message;
    QString raw;
    int lineNumber = 0; // 0-based line index in the file
};

struct ErrorType {
    QString key;
    QString title;
    QString preview;
    QString kind;
    QString site;   // module:fun/arity:line, may be empty
    QString origin; // module:fun/arity from the log line prefix
    QString domain;
    int count = 0;
    int datedCount = 0;
    qint64 firstMs = 0;
    qint64 lastMs = 0;
    QHash<QString, int> levelCounts;
    QVector<Sample> samples;
    QVector<quint32> lineNumbers;
    QVector<qint64> timestamps;
    QVector<int> series;
    int peak = 0;
    int peakBucket = 0;
    double share = 0.0;
};

struct Result {
    QString filePath;
    qint64 fileSize = 0;
    qint64 lines = 0;
    qint64 parsed = 0;
    qint64 matched = 0;
    qint64 skipped = 0;
    qint64 unparsed = 0;
    qint64 minMs = 0;
    qint64 maxMs = 0;
    qint64 startMs = 0;
    qint64 stepMs = 0;
    int bucketCount = 0;
    int totalEvents = 0;
    qint64 datedCount = 0;
    bool hasTime = false;
    bool canceled = false;
    bool utc = true;
    QString error;
    QVector<ErrorType> types;
    QVector<int> totals;
};

// Scans the file, extracts typical errors and aggregates them into time buckets.
// `canceled` is polled between chunks; `progress` receives 0..100.
Result analyzeFile( const QString& filePath, const Options& options,
                    const std::atomic_bool& canceled,
                    const std::function<void( int )>& progress = {} );

// Formatting helpers shared by the UI.
QString formatDuration( qint64 milliseconds );
QString formatTimestamp( qint64 milliseconds, bool withSeconds = true, bool utc = true );
QString formatBucketLabel( qint64 milliseconds, qint64 stepMs, bool multiDay, bool utc = true );
QString levelLabel( const QString& level );

} // namespace klogg::analytics

Q_DECLARE_METATYPE( klogg::analytics::Result );
