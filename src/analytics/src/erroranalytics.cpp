/*
 * Error analytics for klogg.
 *
 * This module is part of a klogg fork and is distributed under the terms of
 * the GNU General Public License v3 or later, like the rest of klogg.
 *
 * The log parsing and template extraction logic is a C++ port of the Loger
 * utility (MIT licensed).
 */

#include "erroranalytics.h"

#include <QDate>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QTime>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace klogg::analytics {

namespace {

constexpr qint64 kSecond = 1000LL;
constexpr qint64 kMinute = 60LL * kSecond;
constexpr qint64 kHour = 60LL * kMinute;
constexpr qint64 kDay = 24LL * kHour;
constexpr int kMaxMessageLength = 24000;
constexpr int kMaxRawLength = 48000;
constexpr int kMaxSamples = 3;

struct Origin {
    QString module;
    QString fun;
    int arity = 0;
    int line = 0;
    bool valid = false;
};

struct Site {
    QString module;
    QString fun;
    int arity = 0;
    int line = -1;
    bool valid = false;
};

struct Signature {
    QString kind;
    Site site;
};

struct Event {
    qint64 timestampMs = 0;
    QString level;
    QString domain;
    QString message;
    QString raw;
    QString format;
    int lineNumber = 0;
    QVector<quint32> lineNumbers;
    Origin origin;
};

struct TypeData {
    ErrorType type;
    QVector<qint64> times;
};

const QHash<QString, QString>& levelAliases()
{
    static const QHash<QString, QString> aliases = {
        { QStringLiteral( "emergency" ), QStringLiteral( "emergency" ) },
        { QStringLiteral( "emerg" ), QStringLiteral( "emergency" ) },
        { QStringLiteral( "alert" ), QStringLiteral( "alert" ) },
        { QStringLiteral( "critical" ), QStringLiteral( "critical" ) },
        { QStringLiteral( "crit" ), QStringLiteral( "critical" ) },
        { QStringLiteral( "fatal" ), QStringLiteral( "critical" ) },
        { QStringLiteral( "panic" ), QStringLiteral( "critical" ) },
        { QStringLiteral( "error" ), QStringLiteral( "error" ) },
        { QStringLiteral( "err" ), QStringLiteral( "error" ) },
        { QStringLiteral( "warning" ), QStringLiteral( "warning" ) },
        { QStringLiteral( "warn" ), QStringLiteral( "warning" ) },
        { QStringLiteral( "notice" ), QStringLiteral( "notice" ) },
        { QStringLiteral( "info" ), QStringLiteral( "info" ) },
        { QStringLiteral( "information" ), QStringLiteral( "info" ) },
        { QStringLiteral( "debug" ), QStringLiteral( "debug" ) },
        { QStringLiteral( "trace" ), QStringLiteral( "debug" ) },
    };
    return aliases;
}

QString normalizeLevel( const QString& raw )
{
    if ( raw.isEmpty() ) {
        return QStringLiteral( "unknown" );
    }
    const auto value = raw.trimmed().toLower();
    return levelAliases().value( value, QStringLiteral( "unknown" ) );
}

bool isWarningOrWorse( const QString& level )
{
    return level == QLatin1String( "error" ) || level == QLatin1String( "critical" )
           || level == QLatin1String( "alert" ) || level == QLatin1String( "emergency" );
}

bool levelAllowed( const QString& level, LevelFilter filter )
{
    if ( isWarningOrWorse( level ) ) {
        return true;
    }
    if ( level == QLatin1String( "warning" ) ) {
        return filter != LevelFilter::Errors;
    }
    return filter == LevelFilter::All;
}

const QRegularExpression& erlangLineRe()
{
    static const QRegularExpression re(
        QStringLiteral( R"(^(\d{4}-\d{2}-\d{2})[T ](\d{2}:\d{2}:\d{2})(?:[.,](\d{1,9}))?\s*(?:<([^>\s]+)>)?\s*\[([A-Za-z]+)\]\s*(?:\[([^\]]*)\])?\s*([\s\S]*)$)" ) );
    return re;
}

const QRegularExpression& genericLineRe()
{
    static const QRegularExpression re(
        QStringLiteral( R"(^\[?(\d{4}[-/.]\d{2}[-/.]\d{2})[T ](\d{2}:\d{2}:\d{2})(?:[.,](\d{1,9}))?(Z|[+-]\d{2}:?\d{2})?\]?\s*([\s\S]*)$)" ) );
    return re;
}

const QRegularExpression& syslogLineRe()
{
    static const QRegularExpression re(
        QStringLiteral( R"(^([A-Z][a-z]{2})\s+(\d{1,2})\s+(\d{2}:\d{2}:\d{2})\s+(\S+)\s+([^\s:\[]+)(?:\[(\d+)\])?:\s?([\s\S]*)$)" ) );
    return re;
}

const QRegularExpression& originRe()
{
    static const QRegularExpression re(
        QStringLiteral( R"(^([a-z][\w@]*):([\w@]+)/(\d+):(\d+)(?=\s|$))" ) );
    return re;
}

const QRegularExpression& frameRe()
{
    static const QRegularExpression re(
        QStringLiteral( R"(\{([a-z][\w@]*)\s*,\s*([\w@]+)\s*,\s*(\d+)\s*(?:,\s*\[)?)" ) );
    return re;
}

const QRegularExpression& frameLineRe()
{
    static const QRegularExpression re( QStringLiteral( R"(\{line\s*,\s*(\d+)\})" ) );
    return re;
}

const QRegularExpression& kindRe()
{
    static const QRegularExpression re(
        QStringLiteral(
            R"(\b(function_clause|badarg|badarith|badmatch|badrecord|badfun|badarity|case_clause|if_clause|try_clause|undef|noproc|timeout|econnrefused|econnreset|ehostunreach|enetunreach|closed|enospc|enomem|eacces|enoent|enotdir|eisdir|epipe|nxdomain|servfail|refused|system_limit|out_of_memory|bad_return_value|bad_return|bad_generator|bad_filter|already_started|not_found|invalid_arg)\b)" ),
        QRegularExpression::CaseInsensitiveOption );
    return re;
}

const QSet<QString>& internalModules()
{
    static const QSet<QString> modules = {
        QStringLiteral( "erlang" ),        QStringLiteral( "gen" ),
        QStringLiteral( "gen_fsm" ),       QStringLiteral( "gen_server" ),
        QStringLiteral( "gen_statem" ),    QStringLiteral( "gen_event" ),
        QStringLiteral( "proc_lib" ),      QStringLiteral( "supervisor" ),
        QStringLiteral( "supervisor_bridge" ), QStringLiteral( "application" ),
        QStringLiteral( "application_master" ), QStringLiteral( "application_controller" ),
        QStringLiteral( "error_logger" ),  QStringLiteral( "error_handler" ),
        QStringLiteral( "logger" ),        QStringLiteral( "logger_backend" ),
        QStringLiteral( "logger_filters" ), QStringLiteral( "code_server" ),
        QStringLiteral( "file" ),          QStringLiteral( "file_io_server" ),
        QStringLiteral( "io" ),            QStringLiteral( "io_lib" ),
        QStringLiteral( "rpc" ),           QStringLiteral( "global" ),
        QStringLiteral( "timer" ),         QStringLiteral( "ets" ),
        QStringLiteral( "lists" ),         QStringLiteral( "maps" ),
        QStringLiteral( "proplists" ),     QStringLiteral( "string" ),
        QStringLiteral( "binary" ),        QStringLiteral( "unicode" ),
        QStringLiteral( "unicode_util" ),
    };
    return modules;
}

int fractionToMs( const QString& fraction )
{
    if ( fraction.isEmpty() ) {
        return 0;
    }
    QString value = fraction.left( 3 );
    while ( value.size() < 3 ) {
        value.append( QLatin1Char( '0' ) );
    }
    return value.toInt();
}

bool parseDateTime( const QString& dateText, const QString& timeText, const QString& fraction,
                    const QString& offset, bool utc, qint64& resultMs )
{
    const auto date = QDate::fromString( dateText, QStringLiteral( "yyyy-MM-dd" ) );
    const auto time = QTime::fromString( timeText, QStringLiteral( "HH:mm:ss" ) );
    if ( !date.isValid() || !time.isValid() ) {
        return false;
    }

    const auto withMs = time.addMSecs( fractionToMs( fraction ) );
    QDateTime dateTime( date, withMs, utc ? Qt::UTC : Qt::LocalTime );

    if ( !offset.isEmpty() ) {
        dateTime = QDateTime( date, withMs, Qt::UTC );
        if ( offset != QLatin1String( "Z" ) ) {
            const auto match
                = QRegularExpression( QStringLiteral( R"(^([+-])(\d{2}):?(\d{2})$)" ) )
                      .match( offset );
            if ( match.hasMatch() ) {
                const auto minutes = match.captured( 2 ).toInt() * 60
                                     + match.captured( 3 ).toInt();
                const auto sign = match.captured( 1 ) == QLatin1String( "-" ) ? -1 : 1;
                dateTime = dateTime.addSecs( -sign * minutes * 60 );
            }
        }
    }

    resultMs = dateTime.toMSecsSinceEpoch();
    return true;
}

void splitDomain( const QString& raw, QString& domain )
{
    domain = raw.trimmed();
}

Origin extractOrigin( const QString& message )
{
    Origin origin;
    const auto match = originRe().match( message );
    if ( match.hasMatch() ) {
        origin.module = match.captured( 1 );
        origin.fun = match.captured( 2 );
        origin.arity = match.captured( 3 ).toInt();
        origin.line = match.captured( 4 ).toInt();
        origin.valid = true;
    }
    return origin;
}

Signature extractSignature( const QString& message )
{
    Signature signature;

    const auto terminate = QRegularExpression(
                               QStringLiteral( R"(Error in terminate:\s*([a-z_][\w]*))" ),
                               QRegularExpression::CaseInsensitiveOption )
                               .match( message );
    if ( terminate.hasMatch() ) {
        signature.kind = terminate.captured( 1 ).toLower();
    }

    if ( signature.kind.isEmpty() ) {
        const auto kindMatch = kindRe().match( message );
        if ( kindMatch.hasMatch() ) {
            signature.kind = kindMatch.captured( 1 ).toLower();
        }
    }

    Site firstFrame;
    Site firstExternalFrame;
    auto iterator = frameRe().globalMatch( message );
    while ( iterator.hasNext() ) {
        const auto match = iterator.next();
        Site frame;
        frame.module = match.captured( 1 );
        frame.fun = match.captured( 2 );
        frame.arity = match.captured( 3 ).toInt();
        frame.valid = true;

        const auto lineMatch
            = frameLineRe().match( message.mid( match.capturedStart(), 400 ) );
        if ( lineMatch.hasMatch() ) {
            frame.line = lineMatch.captured( 1 ).toInt();
        }

        if ( !firstFrame.valid ) {
            firstFrame = frame;
        }
        if ( !internalModules().contains( frame.module ) && !firstExternalFrame.valid ) {
            firstExternalFrame = frame;
        }
    }

    signature.site = firstExternalFrame.valid ? firstExternalFrame : firstFrame;
    return signature;
}

QString siteBase( const Site& site )
{
    if ( !site.valid ) {
        return {};
    }
    return QStringLiteral( "%1:%2/%3" )
        .arg( site.module, site.fun, QString::number( site.arity ) );
}

QString siteDisplay( const Site& site )
{
    if ( !site.valid ) {
        return {};
    }
    auto text = siteBase( site );
    if ( site.line >= 0 ) {
        text += QLatin1Char( ':' ) + QString::number( site.line );
    }
    return text;
}

QString originBase( const Origin& origin )
{
    if ( !origin.valid ) {
        return {};
    }
    return QStringLiteral( "%1:%2/%3" )
        .arg( origin.module, origin.fun, QString::number( origin.arity ) );
}

struct NormalizationRule {
    QRegularExpression expression;
    QString replacement;
};

const std::vector<NormalizationRule>& normalizationRules()
{
    static const std::vector<NormalizationRule> rules = {
        { QRegularExpression( QStringLiteral( R"(\x1b\[[0-9;]*[A-Za-z])" ) ), QString() },
        { QRegularExpression( QStringLiteral( R"(<\d+\.\d+\.\d+>)" ) ),
          QStringLiteral( "<pid>" ) },
        { QRegularExpression( QStringLiteral( R"(#Ref<[^>]*>)" ) ),
          QStringLiteral( "#Ref<…>" ) },
        { QRegularExpression( QStringLiteral( R"(#Port<[^>]*>)" ) ),
          QStringLiteral( "#Port<…>" ) },
        { QRegularExpression( QStringLiteral( R"(#Fun<[^>]*>)" ) ),
          QStringLiteral( "#Fun<…>" ) },
        { QRegularExpression(
              QStringLiteral( R"(<<(?:"(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*')(?:\.{3})?>>)" ),
              QRegularExpression::DotMatchesEverythingOption ),
          QStringLiteral( R"(<<"…">>)" ) },
        { QRegularExpression( QStringLiteral( R"re((?<![\w])"(?:[^"\\]|\\.)*")re" ) ),
          QStringLiteral( "\"…\"" ) },
        { QRegularExpression(
              QStringLiteral( R"((?:[A-Za-z]:)?(?:/[\w.@+-]+){2,}/([\w.@+-]+\.\w+))" ) ),
          QStringLiteral( "…/\\1" ) },
        { QRegularExpression(
              QStringLiteral( R"(\b\d{1,3}(?:\.\d{1,3}){3}(?::\d+)?\b)" ) ),
          QStringLiteral( "<ip>" ) },
        { QRegularExpression( QStringLiteral(
              R"(\b[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\b)" ),
              QRegularExpression::CaseInsensitiveOption ),
          QStringLiteral( "<uuid>" ) },
        { QRegularExpression( QStringLiteral( R"(\b0x[0-9a-f]+\b)" ),
                              QRegularExpression::CaseInsensitiveOption ),
          QStringLiteral( "0x…" ) },
        { QRegularExpression( QStringLiteral( R"(\b[0-9a-f]{24,}\b)" ),
                              QRegularExpression::CaseInsensitiveOption ),
          QStringLiteral( "<hex>" ) },
        { QRegularExpression( QStringLiteral(
              R"(\b\d{4}-\d{2}-\d{2}[T ]\d{2}:\d{2}:\d{2}(?:[.,]\d+)?(?:Z|[+-]\d{2}:?\d{2})?\b)" ) ),
          QStringLiteral( "<ts>" ) },
        { QRegularExpression( QStringLiteral( R"(\b\d{2}:\d{2}:\d{2}(?:[.,]\d+)?\b)" ) ),
          QStringLiteral( "<time>" ) },
        { QRegularExpression( QStringLiteral( R"(\b[A-Za-z0-9+/]{40,}={0,2}\b)" ) ),
          QStringLiteral( "<blob>" ) },
        { QRegularExpression( QStringLiteral( R"(\d+(?:\.\d+)?)" ) ),
          QStringLiteral( "#" ) },
    };
    return rules;
}

QString normalizeMessage( const QString& input )
{
    auto text = input.left( 6000 );
    for ( const auto& rule : normalizationRules() ) {
        text.replace( rule.expression, rule.replacement );
    }
    return text.simplified();
}

QString previewOf( const QString& text, int maxLength = 220 )
{
    const auto source = text.isEmpty() ? QStringLiteral( "<empty message>" ) : text;
    if ( source.size() <= maxLength ) {
        return source;
    }
    auto cut = source.lastIndexOf( QLatin1Char( ' ' ), maxLength - 1 );
    if ( cut < maxLength * 6 / 10 ) {
        cut = maxLength - 1;
    }
    return source.left( cut ).trimmed() + QChar( 0x2026 );
}

QString groupKey( const QString& kind, const QString& site, const QString& origin,
                  const QString& message, GroupMode mode )
{
    const auto head = message.left( 180 );
    switch ( mode ) {
    case GroupMode::Site:
        return kind + QChar( 0x1f ) + ( site.isEmpty() ? origin : site );
    case GroupMode::Module:
        return kind + QChar( 0x1f )
               + ( site.isEmpty() ? origin : site ).section( QLatin1Char( ':' ), 0, 0 );
    case GroupMode::Message:
        return kind + QChar( 0x1f ) + head;
    case GroupMode::Template:
    default:
        return kind + QChar( 0x1f ) + site + QChar( 0x1f ) + origin + QChar( 0x1f ) + head;
    }
}

bool looksLikeContinuation( const QString& text )
{
    if ( text.isEmpty() ) {
        return false;
    }
    const auto first = text.at( 0 );
    if ( first.isSpace() ) {
        return true;
    }
    static const QString markers = QStringLiteral( "[{})]=#" );
    return markers.contains( first );
}

QString cleanLine( const QByteArray& bytes )
{
    auto text = QString::fromUtf8( bytes );
    while ( text.endsWith( QLatin1Char( '\n' ) ) || text.endsWith( QLatin1Char( '\r' ) ) ) {
        text.chop( 1 );
    }
    if ( !text.isEmpty() && text.at( 0 ) == QChar( 0xFEFF ) ) {
        text.remove( 0, 1 );
    }
    return text;
}

bool parseLineLevelAndDomain( const QString& text, QString& level, QString& domain,
                              QString& rest )
{
    level.clear();
    domain.clear();
    rest = text;

    static const QRegularExpression bracketLevel( QStringLiteral( R"(^\[([A-Za-z]+)\]\s*)" ) );
    static const QRegularExpression upperLevel( QStringLiteral(
        R"(^(EMERGENCY|EMERG|ALERT|CRITICAL|CRIT|FATAL|PANIC|ERROR|ERR|WARNING|WARN|NOTICE|INFORMATION|INFO|DEBUG|TRACE)\b(?:\s*[:\-–—]\s*|\s+))" ) );
    static const QRegularExpression domainRe( QStringLiteral( R"(^\[([^\][]+)\]\s*)" ) );

    const auto bracket = bracketLevel.match( rest );
    if ( bracket.hasMatch() && levelAliases().contains( bracket.captured( 1 ).toLower() ) ) {
        level = normalizeLevel( bracket.captured( 1 ) );
        rest.remove( 0, bracket.capturedLength() );
    }
    else {
        const auto upper = upperLevel.match( rest );
        if ( upper.hasMatch() && upper.captured( 1 ) == upper.captured( 1 ).toUpper() ) {
            level = normalizeLevel( upper.captured( 1 ) );
            rest.remove( 0, upper.capturedLength() );
        }
    }

    const auto domainMatch = domainRe.match( rest );
    if ( domainMatch.hasMatch() ) {
        domain = domainMatch.captured( 1 );
        rest.remove( 0, domainMatch.capturedLength() );
    }

    return !level.isEmpty();
}

QString inferLevel( const QString& text )
{
    static const QRegularExpression logfmt(
        QStringLiteral( R"(\blevel=(emergency|alert|critical|crit|fatal|panic|error|err|warning|warn|notice|info|debug|trace)\b)" ),
        QRegularExpression::CaseInsensitiveOption );
    const auto logfmtMatch = logfmt.match( text );
    if ( logfmtMatch.hasMatch() ) {
        return normalizeLevel( logfmtMatch.captured( 1 ) );
    }

    if ( QRegularExpression( QStringLiteral( R"(\b(emergency|panic)\b)" ),
                             QRegularExpression::CaseInsensitiveOption )
             .match( text )
             .hasMatch() ) {
        return QStringLiteral( "emergency" );
    }
    if ( QRegularExpression( QStringLiteral( R"(\b(critical|fatal)\b)" ),
                             QRegularExpression::CaseInsensitiveOption )
             .match( text )
             .hasMatch() ) {
        return QStringLiteral( "critical" );
    }
    if ( QRegularExpression( QStringLiteral( R"(\berror\b)" ),
                             QRegularExpression::CaseInsensitiveOption )
             .match( text )
             .hasMatch() ) {
        return QStringLiteral( "error" );
    }
    if ( QRegularExpression( QStringLiteral( R"(\bwarn(?:ing)?\b)" ),
                             QRegularExpression::CaseInsensitiveOption )
             .match( text )
             .hasMatch() ) {
        return QStringLiteral( "warning" );
    }
    return {};
}

bool parseLine( const QString& text, int lineNumber, bool utc, Event& event )
{
    const auto erlang = erlangLineRe().match( text );
    if ( erlang.hasMatch() ) {
        qint64 timestamp = 0;
        if ( !parseDateTime( erlang.captured( 1 ), erlang.captured( 2 ), erlang.captured( 3 ),
                             {}, utc, timestamp ) ) {
            return false;
        }

        event.timestampMs = timestamp;
        event.level = normalizeLevel( erlang.captured( 5 ) );
        splitDomain( erlang.captured( 6 ), event.domain );
        event.message = erlang.captured( 7 );
        event.raw = text;
        event.format = QStringLiteral( "erlang" );
        event.lineNumber = lineNumber;
        event.origin = extractOrigin( event.message );
        return true;
    }

    const auto generic = genericLineRe().match( text );
    if ( generic.hasMatch() ) {
        qint64 timestamp = 0;
        if ( !parseDateTime( generic.captured( 1 ), generic.captured( 2 ), generic.captured( 3 ),
                             generic.captured( 4 ), utc, timestamp ) ) {
            return false;
        }

        QString level;
        QString domain;
        QString rest;
        parseLineLevelAndDomain( generic.captured( 5 ), level, domain, rest );
        if ( level.isEmpty() ) {
            level = inferLevel( rest );
        }

        event.timestampMs = timestamp;
        event.level = level.isEmpty() ? QStringLiteral( "unknown" ) : level;
        splitDomain( domain, event.domain );
        event.message = rest;
        event.raw = text;
        event.format = QStringLiteral( "generic" );
        event.lineNumber = lineNumber;
        event.origin = extractOrigin( event.message );
        return true;
    }

    const auto syslog = syslogLineRe().match( text );
    if ( syslog.hasMatch() ) {
        static const QHash<QString, int> months = {
            { QStringLiteral( "Jan" ), 1 },  { QStringLiteral( "Feb" ), 2 },
            { QStringLiteral( "Mar" ), 3 },  { QStringLiteral( "Apr" ), 4 },
            { QStringLiteral( "May" ), 5 },  { QStringLiteral( "Jun" ), 6 },
            { QStringLiteral( "Jul" ), 7 },  { QStringLiteral( "Aug" ), 8 },
            { QStringLiteral( "Sep" ), 9 },  { QStringLiteral( "Oct" ), 10 },
            { QStringLiteral( "Nov" ), 11 }, { QStringLiteral( "Dec" ), 12 },
        };

        const auto month = months.value( syslog.captured( 1 ) );
        if ( month == 0 ) {
            return false;
        }

        const auto time = QTime::fromString( syslog.captured( 3 ), QStringLiteral( "HH:mm:ss" ) );
        if ( !time.isValid() ) {
            return false;
        }

        const auto now = utc ? QDateTime::currentDateTimeUtc() : QDateTime::currentDateTime();
        auto date = QDate( now.date().year(), month, syslog.captured( 2 ).toInt() );
        auto dateTime = QDateTime( date, time, utc ? Qt::UTC : Qt::LocalTime );
        if ( dateTime > now.addSecs( 36 * 60 * 60 ) ) {
            date = QDate( now.date().year() - 1, month, syslog.captured( 2 ).toInt() );
            dateTime = QDateTime( date, time, utc ? Qt::UTC : Qt::LocalTime );
        }

        QString level;
        QString domain;
        QString rest;
        parseLineLevelAndDomain( syslog.captured( 7 ), level, domain, rest );
        if ( level.isEmpty() ) {
            level = inferLevel( rest );
        }
        if ( domain.isEmpty() ) {
            domain = syslog.captured( 5 );
        }

        event.timestampMs = dateTime.toMSecsSinceEpoch();
        event.level = level.isEmpty() ? QStringLiteral( "unknown" ) : level;
        splitDomain( domain, event.domain );
        event.message = rest;
        event.raw = text;
        event.format = QStringLiteral( "syslog" );
        event.lineNumber = lineNumber;
        event.origin = extractOrigin( event.message );
        return true;
    }

    QString level;
    QString domain;
    QString rest;
    if ( parseLineLevelAndDomain( text, level, domain, rest ) ) {
        event.timestampMs = 0;
        event.level = level;
        splitDomain( domain, event.domain );
        event.message = rest;
        event.raw = text;
        event.format = QStringLiteral( "bare" );
        event.lineNumber = lineNumber;
        event.origin = extractOrigin( event.message );
        return true;
    }

    return false;
}

QVector<qint64> stepChoices()
{
    return {
        1000LL,
        2000LL,
        5000LL,
        10000LL,
        15000LL,
        30000LL,
        60000LL,
        2 * 60000LL,
        5 * 60000LL,
        10 * 60000LL,
        15 * 60000LL,
        30 * 60000LL,
        3600000LL,
        2 * 3600000LL,
        3 * 3600000LL,
        6 * 3600000LL,
        12 * 3600000LL,
        24 * 3600000LL,
        2 * 24 * 3600000LL,
        7 * 24 * 3600000LL,
        30 * 24 * 3600000LL,
        90 * 24 * 3600000LL,
        365 * 24 * 3600000LL,
    };
}

qint64 chooseStep( qint64 span )
{
    if ( span <= 0 ) {
        return kMinute;
    }
    const auto target = 90;
    for ( const auto step : stepChoices() ) {
        if ( span / step <= target ) {
            return step;
        }
    }
    return 365 * kDay;
}

qint64 alignStart( qint64 minMs, qint64 stepMs, bool utc )
{
    const auto offset = utc ? 0 : QDateTime::fromMSecsSinceEpoch( minMs ).offsetFromUtc() * 1000LL;
    return ( ( minMs + offset ) / stepMs ) * stepMs - offset;
}

} // namespace

QString formatDuration( qint64 milliseconds )
{
    if ( milliseconds <= 0 ) {
        return QStringLiteral( "0 s" );
    }
    const auto seconds = milliseconds / 1000;
    if ( seconds < 60 ) {
        return QStringLiteral( "%1 s" ).arg( seconds );
    }
    const auto minutes = seconds / 60;
    if ( minutes < 60 ) {
        return QStringLiteral( "%1 min" ).arg( minutes );
    }
    const auto hours = minutes / 60;
    const auto rest = minutes % 60;
    if ( hours < 48 ) {
        return rest == 0 ? QStringLiteral( "%1 h" ).arg( hours )
                         : QStringLiteral( "%1 h %2 min" ).arg( hours ).arg( rest );
    }
    return QStringLiteral( "%1 d" ).arg( hours / 24 );
}

QString formatTimestamp( qint64 milliseconds, bool withSeconds, bool utc )
{
    if ( milliseconds <= 0 ) {
        return QStringLiteral( "—" );
    }
    const auto dateTime = utc ? QDateTime::fromMSecsSinceEpoch( milliseconds, Qt::UTC )
                              : QDateTime::fromMSecsSinceEpoch( milliseconds );
    return dateTime.toString( withSeconds ? QStringLiteral( "dd.MM.yyyy hh:mm:ss" )
                                          : QStringLiteral( "dd.MM.yyyy hh:mm" ) );
}

QString formatBucketLabel( qint64 milliseconds, qint64 stepMs, bool multiDay, bool utc )
{
    const auto dateTime = utc ? QDateTime::fromMSecsSinceEpoch( milliseconds, Qt::UTC )
                              : QDateTime::fromMSecsSinceEpoch( milliseconds );
    if ( stepMs >= kDay ) {
        return dateTime.toString( QStringLiteral( "dd.MM" ) );
    }
    if ( stepMs < kMinute ) {
        return multiDay ? dateTime.toString( QStringLiteral( "dd.MM hh:mm:ss" ) )
                        : dateTime.toString( QStringLiteral( "hh:mm:ss" ) );
    }
    return multiDay ? dateTime.toString( QStringLiteral( "dd.MM hh:mm" ) )
                    : dateTime.toString( QStringLiteral( "hh:mm" ) );
}

QString levelLabel( const QString& level )
{
    if ( level.isEmpty() || level == QLatin1String( "unknown" ) ) {
        return QStringLiteral( "no level" );
    }
    auto label = level;
    label[ 0 ] = label.at( 0 ).toUpper();
    return label;
}

Result analyzeFile( const QString& filePath, const Options& options,
                    const std::atomic_bool& canceled,
                    const std::function<void( int )>& progress )
{
    Result result;
    result.filePath = filePath;
    result.utc = options.utc;

    QFile file( filePath );
    if ( !file.open( QIODevice::ReadOnly ) ) {
        result.error = QStringLiteral( "Cannot open file: %1" ).arg( file.errorString() );
        return result;
    }
    result.fileSize = file.size();

    QVector<TypeData> data;
    QHash<QString, int> indexByKey;

    auto processEvent = [ & ]( const Event& event ) {
        if ( !levelAllowed( event.level, options.levels ) ) {
            result.skipped += 1;
            return;
        }

        const auto signature = extractSignature( event.message );
        auto body = event.message;
        if ( event.origin.valid ) {
            const auto prefix = QStringLiteral( "%1:%2/%3:%4" )
                                    .arg( event.origin.module, event.origin.fun,
                                          QString::number( event.origin.arity ),
                                          QString::number( event.origin.line ) );
            if ( body.startsWith( prefix ) ) {
                body = body.mid( prefix.size() ).trimmed();
            }
        }

        const auto normalized = normalizeMessage( body );
        const auto preview = previewOf( normalized, 220 );
        const auto site = siteBase( signature.site );
        const auto origin = originBase( event.origin );
        const auto key = groupKey( signature.kind, site, origin, normalized, options.groupMode );

        auto index = indexByKey.value( key, -1 );
        if ( index < 0 ) {
            TypeData entry;
            auto& type = entry.type;
            type.key = key;
            if ( !site.isEmpty() ) {
                type.title = site;
            }
            else if ( !origin.isEmpty() ) {
                type.title = origin;
            }
            else if ( !signature.kind.isEmpty() ) {
                type.title = signature.kind;
            }
            else {
                type.title = previewOf( normalized, 80 );
            }
            type.preview = preview;
            type.kind = signature.kind;
            type.site = siteDisplay( signature.site );
            type.origin = origin;
            type.domain = event.domain;
            type.firstMs = 0;
            type.lastMs = 0;

            index = data.size();
            data.push_back( entry );
            indexByKey.insert( key, index );
        }

        auto& entry = data[ index ];
        auto& type = entry.type;
        type.count += 1;

        const auto addPhysicalLine = [ & ]( quint32 line ) {
            type.lineNumbers.push_back( line );
            type.timestamps.push_back( event.timestampMs );
        };
        if ( event.lineNumbers.isEmpty() ) {
            addPhysicalLine( static_cast<quint32>( event.lineNumber ) );
        }
        else {
            for ( const auto line : event.lineNumbers ) {
                addPhysicalLine( line );
            }
        }
        type.levelCounts[ event.level ] += 1;
        if ( event.timestampMs > 0 ) {
            type.datedCount += 1;
            entry.times.push_back( event.timestampMs );
            if ( type.firstMs == 0 || event.timestampMs < type.firstMs ) {
                type.firstMs = event.timestampMs;
            }
            if ( type.lastMs == 0 || event.timestampMs > type.lastMs ) {
                type.lastMs = event.timestampMs;
            }
        }

        if ( type.samples.size() < kMaxSamples ) {
            bool duplicate = false;
            for ( const auto& sample : type.samples ) {
                if ( sample.raw == event.raw ) {
                    duplicate = true;
                    break;
                }
            }
            if ( !duplicate ) {
                Sample sample;
                sample.timestampMs = event.timestampMs;
                sample.level = event.level;
                sample.message = body.simplified().left( 1200 );
                sample.raw = event.raw.left( 1200 );
                if ( event.raw.size() > 1200 ) {
                    sample.raw += QChar( 0x2026 );
                }
                sample.lineNumber = event.lineNumber;
                type.samples.push_back( sample );
            }
        }

        result.matched += 1;
    };

    Event pending;
    bool hasPending = false;

    qint64 lineNumber = 0;
    qint64 lastReportedProgress = -1;
    while ( !file.atEnd() ) {
        if ( canceled.load() ) {
            result.canceled = true;
            break;
        }

        const auto bytes = file.readLine();
        const auto text = cleanLine( bytes );
        result.lines += 1;

        if ( text.trimmed().isEmpty() ) {
            lineNumber += 1;
            continue;
        }

        Event event;
        if ( parseLine( text, static_cast<int>( lineNumber ), options.utc, event ) ) {
            if ( hasPending ) {
                processEvent( pending );
                hasPending = false;
            }
            event.lineNumbers.append( static_cast<quint32>( lineNumber ) );
            pending = event;
            hasPending = true;
            result.parsed += 1;
        }
        else if ( hasPending && pending.format == QLatin1String( "erlang" )
                  && looksLikeContinuation( text ) ) {
            if ( pending.message.size() < kMaxMessageLength ) {
                pending.message += QLatin1Char( '\n' ) + text;
                pending.message.truncate( kMaxMessageLength );
            }
            if ( pending.raw.size() < kMaxRawLength ) {
                pending.raw += QLatin1Char( '\n' ) + text;
                pending.raw.truncate( kMaxRawLength );
            }
            pending.lineNumbers.append( static_cast<quint32>( lineNumber ) );
        }
        else {
            result.unparsed += 1;
        }

        lineNumber += 1;

        if ( progress ) {
            const auto percent
                = result.fileSize > 0
                      ? static_cast<int>( std::min<qint64>( 100, file.pos() * 100 / result.fileSize ) )
                      : 0;
            if ( percent != lastReportedProgress ) {
                lastReportedProgress = percent;
                progress( percent );
            }
        }
    }

    if ( hasPending && !result.canceled ) {
        processEvent( pending );
    }

    if ( result.canceled ) {
        return result;
    }

    // Determine global time range.
    qint64 minMs = std::numeric_limits<qint64>::max();
    qint64 maxMs = std::numeric_limits<qint64>::min();
    for ( const auto& entry : data ) {
        if ( entry.type.firstMs > 0 ) {
            minMs = std::min( minMs, entry.type.firstMs );
            maxMs = std::max( maxMs, entry.type.lastMs );
        }
    }

    if ( minMs != std::numeric_limits<qint64>::max() ) {
        result.hasTime = true;
        result.minMs = minMs;
        result.maxMs = maxMs;

        const auto span = maxMs - minMs;
        result.stepMs = chooseStep( span );
        result.startMs = alignStart( minMs, result.stepMs, options.utc );
        result.bucketCount
            = static_cast<int>( ( maxMs - result.startMs ) / result.stepMs ) + 1;
        while ( result.bucketCount > 2000 ) {
            result.stepMs *= 2;
            result.startMs = alignStart( minMs, result.stepMs, options.utc );
            result.bucketCount
                = static_cast<int>( ( maxMs - result.startMs ) / result.stepMs ) + 1;
        }
        result.totals = QVector<int>( result.bucketCount, 0 );
    }

    // Aggregate into buckets and build the public result.
    std::sort( data.begin(), data.end(), []( const TypeData& left, const TypeData& right ) {
        if ( left.type.count != right.type.count ) {
            return left.type.count > right.type.count;
        }
        const auto leftFirst = left.type.firstMs == 0 ? std::numeric_limits<qint64>::max()
                                                      : left.type.firstMs;
        const auto rightFirst = right.type.firstMs == 0 ? std::numeric_limits<qint64>::max()
                                                        : right.type.firstMs;
        return leftFirst < rightFirst;
    } );

    result.types.reserve( data.size() );
    for ( auto& entry : data ) {
        auto& type = entry.type;
        type.series = QVector<int>( result.bucketCount, 0 );

        if ( result.bucketCount > 0 ) {
            for ( const auto timestamp : entry.times ) {
                auto bucket = static_cast<int>( ( timestamp - result.startMs ) / result.stepMs );
                bucket = std::max( 0, std::min( result.bucketCount - 1, bucket ) );
                type.series[ bucket ] += 1;
                result.totals[ bucket ] += 1;
            }
        }

        for ( int i = 0; i < type.series.size(); ++i ) {
            if ( type.series[ i ] > type.peak ) {
                type.peak = type.series[ i ];
                type.peakBucket = i;
            }
        }

        result.totalEvents += type.count;
        result.datedCount += type.datedCount;
        entry.times.clear();
        entry.times.squeeze();
        result.types.push_back( std::move( type ) );
    }

    for ( auto& type : result.types ) {
        type.share = result.totalEvents > 0
                         ? static_cast<double>( type.count ) / static_cast<double>( result.totalEvents )
                         : 0.0;
    }

    return result;
}

} // namespace klogg::analytics
