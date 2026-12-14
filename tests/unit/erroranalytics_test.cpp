/*
 * Error analytics for klogg.
 *
 * This module is part of a klogg fork and is distributed under the terms of
 * the GNU General Public License v3 or later, like the rest of klogg.
 */

#include <catch2/catch.hpp>

#include <QDate>
#include <QDateTime>
#include <QFile>
#include <QTime>
#include <QTemporaryDir>

#include <algorithm>
#include <atomic>
#include <numeric>

#include "erroranalytics.h"

using namespace klogg::analytics;

namespace {

QString writeLog( const QTemporaryDir& dir, const QString& contents )
{
    const auto path = dir.filePath( QStringLiteral( "app.log" ) );
    QFile file( path );
    REQUIRE( file.open( QIODevice::WriteOnly | QIODevice::Text ) );
    file.write( contents.toUtf8() );
    file.close();
    return path;
}

Result analyze( const QString& path, GroupMode mode = GroupMode::Template,
                LevelFilter levels = LevelFilter::Errors )
{
    std::atomic_bool canceled{ false };
    Options options;
    options.groupMode = mode;
    options.levels = levels;
    return analyzeFile( path, options, canceled );
}

const auto kHttpStack
    = QStringLiteral( "[{erlang,list_to_binary,[<<\"x\">>]},"
                      "{http_proxy,handle_request,4,[{line,3519}]}]" );

QString fixture()
{
    return QStringLiteral(
               "2026-12-13 10:00:00.000000<0.1.0> [error][sys,ktls] "
               "ktls:tlv_cmd/1:90 suppress read_mac_sec\n"
               "2026-12-13 10:00:30.000000<0.2.0> [error][sys,ktls] "
               "ktls:tlv_cmd/1:90 suppress read_mac_sec\n"
               "2026-12-13 10:01:00.000000<0.3.0> [warning][storage,disk] "
               "disk_monitor:check/0:35 disk usage 90%\n"
               "2026-12-13 10:02:00.000000<0.4.0> [error][http,server] "
               "http_proxy:handle_request/4:3519 {badarg," )
           + kHttpStack + QStringLiteral( "}\n" )
           + QStringLiteral(
               "2026-12-13 10:03:00.000000<0.5.0> [error][http,server] "
               "http_proxy:handle_request/4:3519 badarg in response\n" );
}

} // namespace

TEST_CASE( "Error analytics extracts typical errors", "[analytics]" )
{
    QTemporaryDir dir;
    REQUIRE( dir.isValid() );
    const auto path = writeLog( dir, fixture() );

    const auto result = analyze( path );

    REQUIRE( result.error.isEmpty() );
    CHECK( result.lines == 5 );
    CHECK( result.totalEvents == 4 );
    CHECK( result.types.size() == 3 );
    CHECK( result.types.at( 0 ).count == 2 );
    CHECK( result.types.at( 0 ).lineNumbers.size() == 2 );
    CHECK( result.types.at( 0 ).timestamps.size() == 2 );
    CHECK( result.types.at( 1 ).count == 1 );
    CHECK( result.types.at( 2 ).count == 1 );
    CHECK( result.hasTime );
    CHECK( result.utc );
    CHECK( result.minMs
           == QDateTime( QDate( 2026, 12, 13 ), QTime( 10, 0, 0 ), Qt::UTC )
                  .toMSecsSinceEpoch() );
    CHECK( formatTimestamp( result.minMs, true, true ) == QStringLiteral( "13.12.2026 10:00:00" ) );
    CHECK( formatBucketLabel( result.minMs, 5 * 60 * 1000, false, true )
           == QStringLiteral( "10:00" ) );
    CHECK( result.bucketCount > 1 );
    CHECK( result.totals.size() == result.bucketCount );
    CHECK( std::accumulate( result.totals.begin(), result.totals.end(), 0 ) == 4 );
}

TEST_CASE( "Error analytics groups by crash site", "[analytics]" )
{
    QTemporaryDir dir;
    REQUIRE( dir.isValid() );
    const auto path = writeLog( dir, fixture() );

    const auto result = analyze( path, GroupMode::Site );

    REQUIRE( result.types.size() == 2 );
    const auto http = std::find_if( result.types.begin(), result.types.end(),
                                    []( const ErrorType& type ) {
                                        return type.title.startsWith( QStringLiteral( "http_proxy" ) );
                                    } );
    REQUIRE( http != result.types.end() );
    CHECK( http->count == 2 );
}

TEST_CASE( "Error analytics can include warnings", "[analytics]" )
{
    QTemporaryDir dir;
    REQUIRE( dir.isValid() );
    const auto path = writeLog( dir, fixture() );

    const auto result = analyze( path, GroupMode::Template, LevelFilter::All );

    CHECK( result.totalEvents == 5 );
    CHECK( result.types.size() == 4 );
}

TEST_CASE( "Error analytics joins multiline crash reports", "[analytics]" )
{
    QTemporaryDir dir;
    REQUIRE( dir.isValid() );
    const auto path = writeLog(
        dir, QStringLiteral( "2026-12-13 10:00:00.000000<0.1.0> [error][otp,sasl] "
                             "proc_lib:crash_report/4:948 report=[[{initial_call,"
                             "{gen_http_server,init,['Argument__1']}},\n"
                             "    {error_info,{exit,{badarg,\n"
                             "      [{http_proxy,handle_request,4,[{line,3519}]}]}}}]]\n" ) );

    const auto result = analyze( path );

    REQUIRE( result.error.isEmpty() );
    CHECK( result.totalEvents == 1 );
    REQUIRE( result.types.size() == 1 );
    CHECK( result.types.at( 0 ).kind == QStringLiteral( "badarg" ) );
    CHECK( result.types.at( 0 ).site == QStringLiteral( "http_proxy:handle_request/4:3519" ) );
    CHECK( result.types.at( 0 ).lineNumbers.size() == 3 );
    REQUIRE( result.types.at( 0 ).samples.size() == 1 );
    CHECK( result.types.at( 0 ).samples.at( 0 ).lineNumber == 0 );
}

TEST_CASE( "Error analytics parses generic, syslog and bare lines", "[analytics]" )
{
    QTemporaryDir dir;
    REQUIRE( dir.isValid() );
    const auto path = writeLog(
        dir, QStringLiteral(
                 "2026-12-13T10:00:00Z [error] [db] pool:check/1:12 connection timeout\n"
                 "Dec 13 10:00:00 host app[1]: [warning] [disk] disk_monitor:check/0:35 usage 90%\n"
                 "[error] disk full\n" ) );

    const auto result = analyze( path, GroupMode::Template, LevelFilter::All );

    REQUIRE( result.error.isEmpty() );
    CHECK( result.totalEvents == 3 );
    CHECK( result.datedCount == 2 );
    CHECK( result.types.size() == 3 );
    CHECK( result.types.at( 0 ).kind == QStringLiteral( "timeout" ) );
    CHECK( result.types.at( 0 ).origin == QStringLiteral( "pool:check/1" ) );
}

TEST_CASE( "Error analytics handles unreadable files", "[analytics]" )
{
    std::atomic_bool canceled{ false };
    const auto result = analyzeFile( QStringLiteral( "/definitely/not/here.log" ), Options{},
                                     canceled );
    CHECK_FALSE( result.error.isEmpty() );
}
