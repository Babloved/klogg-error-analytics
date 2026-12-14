/*
 * Error analytics for klogg.
 *
 * This module is part of a klogg fork and is distributed under the terms of
 * the GNU General Public License v3 or later, like the rest of klogg.
 */

#include "erroranalyticsdock.h"

#include "errorchartwidget.h"

#include "log.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QSplitter>
#include <QTableWidget>
#include <QCursor>
#include <QTableWidgetItem>
#include <QToolTip>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>

namespace klogg::analytics {

namespace {

const QVector<QColor>& typePalette()
{
    static const QVector<QColor> palette = {
        QColor( "#4f46e5" ), QColor( "#e11d48" ), QColor( "#0ea5e9" ), QColor( "#d97706" ),
        QColor( "#059669" ), QColor( "#7c3aed" ), QColor( "#dc2626" ), QColor( "#0891b2" ),
        QColor( "#c026d3" ), QColor( "#65a30d" ), QColor( "#ea580c" ), QColor( "#475569" ),
    };
    return palette;
}

QColor colorForType( const ErrorType& type )
{
    const auto key = type.kind.isEmpty() ? type.title : type.kind;
    const auto hash = static_cast<uint>( qHash( key ) );
    return typePalette().at( static_cast<int>( hash % static_cast<uint>( typePalette().size() ) ) );
}

QString eventsWord( int count )
{
    return count == 1 ? QStringLiteral( "event" ) : QStringLiteral( "events" );
}

} // namespace

ErrorAnalyticsDock::ErrorAnalyticsDock( QWidget* parent )
    : QDockWidget( tr( "Error analytics" ), parent )
{
    setObjectName( QStringLiteral( "errorAnalyticsDock" ) );
    setAllowedAreas( Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea );
    setMinimumWidth( 480 );
    buildUi();

    connect( &watcher_, &QFutureWatcher<Result>::finished, this,
             &ErrorAnalyticsDock::onAnalysisFinished );
    connect( groupCombo_, QOverload<int>::of( &QComboBox::currentIndexChanged ), this,
             &ErrorAnalyticsDock::onOptionsChanged );
    connect( levelsCombo_, QOverload<int>::of( &QComboBox::currentIndexChanged ), this,
             &ErrorAnalyticsDock::onOptionsChanged );
    connect( utcCheck_, &QCheckBox::toggled, this, &ErrorAnalyticsDock::onOptionsChanged );
    connect( refreshButton_, &QPushButton::clicked, this, &ErrorAnalyticsDock::refresh );
    connect( table_, &QTableWidget::itemSelectionChanged, this,
             &ErrorAnalyticsDock::onSelectionChanged );
    connect( samples_, &QListWidget::itemDoubleClicked, this,
             &ErrorAnalyticsDock::onSampleActivated );
    connect( table_, &QTableWidget::itemDoubleClicked, this,
             &ErrorAnalyticsDock::onTypeActivated );
    connect( chart_, &ErrorChartWidget::bucketClicked, this,
             &ErrorAnalyticsDock::onBucketClicked );

    clearView( tr( "Open a file to analyze typical errors" ) );
}

ErrorAnalyticsDock::~ErrorAnalyticsDock()
{
    if ( cancelToken_ ) {
        cancelToken_->store( true );
    }
}

void ErrorAnalyticsDock::buildUi()
{
    auto* content = new QWidget( this );
    auto* layout = new QVBoxLayout( content );
    layout->setContentsMargins( 8, 8, 8, 8 );
    layout->setSpacing( 6 );

    auto* controls = new QHBoxLayout();
    controls->setSpacing( 6 );

    groupCombo_ = new QComboBox( content );
    groupCombo_->addItem( tr( "By template" ), static_cast<int>( GroupMode::Template ) );
    groupCombo_->addItem( tr( "By crash site" ), static_cast<int>( GroupMode::Site ) );
    groupCombo_->addItem( tr( "By module" ), static_cast<int>( GroupMode::Module ) );
    groupCombo_->addItem( tr( "By message" ), static_cast<int>( GroupMode::Message ) );
    groupCombo_->setToolTip( tr( "How similar errors are merged into one type" ) );

    levelsCombo_ = new QComboBox( content );
    levelsCombo_->addItem( tr( "Errors" ), static_cast<int>( LevelFilter::Errors ) );
    levelsCombo_->addItem( tr( "Errors + warnings" ),
                           static_cast<int>( LevelFilter::ErrorsAndWarnings ) );
    levelsCombo_->addItem( tr( "All levels" ), static_cast<int>( LevelFilter::All ) );

    utcCheck_ = new QCheckBox( tr( "UTC" ), content );
    utcCheck_->setChecked( true );
    utcCheck_->setToolTip(
        tr( "Interpret timestamps without an explicit timezone as UTC" ) );

    refreshButton_ = new QPushButton( tr( "Analyze" ), content );
    refreshButton_->setToolTip( tr( "Re-scan the current file" ) );

    groupCombo_->setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Fixed );
    levelsCombo_->setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Fixed );
    controls->addWidget( groupCombo_, 1 );
    controls->addWidget( levelsCombo_, 1 );
    controls->addWidget( utcCheck_ );
    controls->addWidget( refreshButton_ );
    layout->addLayout( controls );

    fileLabel_ = new QLabel( tr( "No file opened" ), content );
    auto fileFont = fileLabel_->font();
    fileFont.setBold( true );
    fileLabel_->setFont( fileFont );
    fileLabel_->setTextInteractionFlags( Qt::TextSelectableByMouse );
    fileLabel_->setToolTip( tr( "File being analyzed" ) );
    layout->addWidget( fileLabel_ );

    summaryLabel_ = new QLabel( content );
    summaryLabel_->setWordWrap( true );
    layout->addWidget( summaryLabel_ );

    selectionLabel_ = new QLabel( content );
    selectionLabel_->setWordWrap( false );
    selectionLabel_->setToolTip( tr( "Selected error template" ) );
    layout->addWidget( selectionLabel_ );

    progressBar_ = new QProgressBar( content );
    progressBar_->setRange( 0, 0 );
    progressBar_->setTextVisible( false );
    progressBar_->setFixedHeight( 5 );
    progressBar_->hide();
    layout->addWidget( progressBar_ );

    splitter_ = new QSplitter( Qt::Vertical, content );
    splitter_->setChildrenCollapsible( false );

    table_ = new QTableWidget( content );
    table_->setColumnCount( 2 );
    table_->setHorizontalHeaderLabels( { tr( "Events" ), tr( "Error" ) } );
    table_->verticalHeader()->setVisible( false );
    table_->setSelectionBehavior( QAbstractItemView::SelectRows );
    table_->setSelectionMode( QAbstractItemView::SingleSelection );
    table_->setEditTriggers( QAbstractItemView::NoEditTriggers );
    table_->setAlternatingRowColors( true );
    table_->setShowGrid( false );
    table_->setWordWrap( false );
    table_->horizontalHeader()->setStretchLastSection( true );
    table_->horizontalHeader()->setSectionResizeMode( 0, QHeaderView::Fixed );
    table_->setColumnWidth( 0, 58 );
    splitter_->addWidget( table_ );

    chart_ = new ErrorChartWidget( content );
    splitter_->addWidget( chart_ );

    auto* samplesBox = new QWidget( content );
    auto* samplesLayout = new QVBoxLayout( samplesBox );
    samplesLayout->setContentsMargins( 0, 0, 0, 0 );
    samplesLayout->setSpacing( 2 );

    auto* samplesHeader = new QWidget( samplesBox );
    auto* samplesHeaderLayout = new QHBoxLayout( samplesHeader );
    samplesHeaderLayout->setContentsMargins( 0, 0, 0, 0 );
    samplesHeaderLayout->setSpacing( 6 );
    samplesTitle_ = new QLabel( tr( "Samples" ), samplesHeader );
    showEventsButton_ = new QPushButton( tr( "Show all events" ), samplesHeader );
    showEventsButton_->setToolTip(
        tr( "Filter the log to all events of the selected error type" ) );
    showEventsButton_->setEnabled( false );
    samplesHeaderLayout->addWidget( samplesTitle_ );
    samplesHeaderLayout->addStretch( 1 );
    samplesHeaderLayout->addWidget( showEventsButton_ );
    samplesLayout->addWidget( samplesHeader );

    connect( showEventsButton_, &QPushButton::clicked, this,
             &ErrorAnalyticsDock::showSelectedEvents );
    samples_ = new QListWidget( samplesBox );
    samples_->setAlternatingRowColors( false );
    samples_->setSelectionMode( QAbstractItemView::SingleSelection );
    samples_->setTextElideMode( Qt::ElideRight );
    samples_->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
    samples_->setUniformItemSizes( true );
    samples_->setToolTip( tr( "Double-click a sample to jump to its line in the log" ) );
    samplesLayout->addWidget( samples_, 1 );
    splitter_->addWidget( samplesBox );

    auto tableFont = table_->font();
    tableFont.setPointSizeF( std::max( 8.0, tableFont.pointSizeF() - 1.5 ) );
    table_->setFont( tableFont );

    auto samplesFont = samples_->font();
    samplesFont.setPointSizeF( std::max( 8.0, samplesFont.pointSizeF() - 1.0 ) );
    samples_->setFont( samplesFont );

    splitter_->setStretchFactor( 0, 3 );
    splitter_->setStretchFactor( 1, 2 );
    splitter_->setStretchFactor( 2, 2 );
    splitter_->setSizes( { 280, 190, 160 } );
    layout->addWidget( splitter_, 1 );

    setWidget( content );
}

Options ErrorAnalyticsDock::currentOptions() const
{
    Options options;
    options.groupMode = static_cast<GroupMode>( groupCombo_->currentData().toInt() );
    options.levels = static_cast<LevelFilter>( levelsCombo_->currentData().toInt() );
    options.utc = utcCheck_->isChecked();
    return options;
}

QString ErrorAnalyticsDock::currentFile() const
{
    return currentPath_;
}

void ErrorAnalyticsDock::analyzeFile( const QString& filePath, bool force )
{
    if ( filePath.isEmpty() ) {
        currentPath_.clear();
        hasResult_ = false;
        fileLabel_->setText( tr( "No file opened" ) );
        fileLabel_->setToolTip( {} );
        summaryLabel_->clear();
        clearView( tr( "Open a file to analyze typical errors" ) );
        return;
    }

    const QFileInfo info( filePath );
    if ( !force && hasResult_ && filePath == currentPath_
         && info.lastModified().toMSecsSinceEpoch() == currentMtime_ ) {
        return;
    }

    if ( running_ ) {
        pendingPath_ = filePath;
        if ( cancelToken_ ) {
            cancelToken_->store( true );
        }
        return;
    }

    startAnalysis( filePath );
}

void ErrorAnalyticsDock::startAnalysis( const QString& filePath )
{
    const QFileInfo info( filePath );
    currentPath_ = filePath;
    currentMtime_ = info.lastModified().toMSecsSinceEpoch();
    fileLabel_->setText( info.fileName() );
    fileLabel_->setToolTip( filePath );
    summaryLabel_->setText( tr( "Analyzing %1…" ).arg( info.fileName() ) );
    table_->setRowCount( 0 );
    samples_->clear();
    samplesTitle_->setText( tr( "Samples" ) );
    chart_->showMessage( tr( "Analyzing…" ) );

    running_ = true;
    setBusy( true );

    auto token = std::make_shared<std::atomic_bool>( false );
    cancelToken_ = token;
    const auto options = currentOptions();

    auto future = QtConcurrent::run( [ filePath, options, token ]() {
        return klogg::analytics::analyzeFile( filePath, options, *token );
    } );
    watcher_.setFuture( future );
}

void ErrorAnalyticsDock::onAnalysisFinished()
{
    const auto result = watcher_.result();
    running_ = false;
    setBusy( false );

    const auto nextPath = pendingPath_;
    pendingPath_.clear();

    if ( !result.canceled ) {
        applyResult( result );
    }

    if ( !nextPath.isEmpty() ) {
        startAnalysis( nextPath );
    }
}

void ErrorAnalyticsDock::applyResult( const Result& result )
{
    lastResult_ = result;

    if ( !result.error.isEmpty() ) {
        LOG_WARNING << "Error analytics failed:" << result.error;
        hasResult_ = false;
        showEventsButton_->setEnabled( false );
        selectionDetails_.clear();
        selectionLabel_->clear();
        summaryLabel_->setText( result.error );
        table_->setRowCount( 0 );
        samples_->clear();
        chart_->showMessage( result.error );
        return;
    }

    hasResult_ = true;
    LOG_INFO << "Error analytics:" << result.types.size() << "types," << result.totalEvents
             << "events in" << result.filePath;
    fileLabel_->setText( QFileInfo( result.filePath ).fileName() );
    fileLabel_->setToolTip( result.filePath );

    auto summary = tr( "%1 %2 · %3 %4" )
                       .arg( result.totalEvents )
                       .arg( eventsWord( result.totalEvents ) )
                       .arg( result.types.size() )
                       .arg( result.types.size() == 1 ? tr( "type" ) : tr( "types" ) );
    if ( result.hasTime ) {
        summary += tr( " · %1" ).arg( formatDuration( result.maxMs - result.minMs ) );
    }
    summary += tr( " · %1 lines" ).arg( result.lines );
    if ( result.unparsed > 0 ) {
        summary += tr( " · %1 unparsed" ).arg( result.unparsed );
    }
    summaryLabel_->setText( summary );

    table_->setUpdatesEnabled( false );
    table_->setRowCount( result.types.size() );
    for ( int row = 0; row < result.types.size(); ++row ) {
        const auto& type = result.types.at( row );

        auto* countItem = new QTableWidgetItem( QString::number( type.count ) );
        countItem->setTextAlignment( Qt::AlignRight | Qt::AlignVCenter );
        countItem->setData( Qt::UserRole, row );
        table_->setItem( row, 0, countItem );

        auto title = type.title;
        if ( !type.kind.isEmpty() ) {
            title += QStringLiteral( " · " ) + type.kind;
        }
        auto* titleItem = new QTableWidgetItem( title );
        titleItem->setToolTip( ( type.site.isEmpty() ? type.origin : type.site )
                                   + QStringLiteral( "\n" ) + type.preview
                                   + QStringLiteral( "\nDouble-click to show all events of this type" ) );
        table_->setItem( row, 1, titleItem );

        table_->setRowHeight( row, 22 );
    }
    table_->setUpdatesEnabled( true );

    showEventsButton_->setEnabled( !result.types.isEmpty() );

    if ( result.types.isEmpty() ) {
        selectedTypeIndex_ = -1;
        selectionDetails_.clear();
        selectionLabel_->clear();
        samples_->clear();
        samplesTitle_->setText( tr( "Samples" ) );
        chart_->showMessage( result.totalEvents == 0
                                 ? tr( "No errors found for the selected levels" )
                                 : tr( "No typical error types found" ) );
        return;
    }

    table_->selectRow( 0 );
    showType( 0 );
}

void ErrorAnalyticsDock::resizeEvent( QResizeEvent* event )
{
    QDockWidget::resizeEvent( event );
    updateSelectionLabel();
}

void ErrorAnalyticsDock::updateSelectionLabel()
{
    if ( selectionDetails_.isEmpty() ) {
        selectionLabel_->clear();
        return;
    }
    selectionLabel_->setText( selectionLabel_->fontMetrics().elidedText(
        selectionDetails_, Qt::ElideRight, std::max( 80, selectionLabel_->width() - 4 ) ) );
}

void ErrorAnalyticsDock::showType( int typeIndex )
{
    if ( typeIndex < 0 || typeIndex >= lastResult_.types.size() ) {
        return;
    }

    selectedTypeIndex_ = typeIndex;
    const auto& type = lastResult_.types.at( typeIndex );

    selectionDetails_ = type.site.isEmpty() ? type.origin : type.site;
    if ( selectionDetails_.isEmpty() ) {
        selectionDetails_ = type.title;
    }
    if ( !type.kind.isEmpty() ) {
        selectionDetails_ += QStringLiteral( " · " ) + type.kind;
    }
    updateSelectionLabel();
    selectionLabel_->setToolTip( type.preview );

    chart_->setSeries( type.series, lastResult_.startMs, lastResult_.stepMs, type.title,
                       colorForType( type ), lastResult_.utc );

    samples_->clear();
    samplesTitle_->setText( tr( "Samples (%1 of %2) — double-click to jump" )
                                .arg( type.samples.size() )
                                .arg( type.count ) );
    samplesTitle_->setToolTip(
        tr( "Only a few sample lines are kept per error type. "
            "Use \"Show all events\" to filter the log to every event of this type." ) );

    for ( const auto& sample : type.samples ) {
        const auto dateTime = sample.timestampMs > 0
                                  ? ( lastResult_.utc
                                          ? QDateTime::fromMSecsSinceEpoch( sample.timestampMs,
                                                                            Qt::UTC )
                                          : QDateTime::fromMSecsSinceEpoch( sample.timestampMs ) )
                                  : QDateTime();
        const auto time = dateTime.isValid() ? dateTime.toString( QStringLiteral( "hh:mm:ss" ) )
                                             : tr( "no time" );
        auto text = QStringLiteral( "#%1  %2  %3  %4" )
                        .arg( sample.lineNumber + 1 )
                        .arg( time, levelLabel( sample.level ), sample.message );
        auto* item = new QListWidgetItem( text, samples_ );
        item->setData( Qt::UserRole, sample.lineNumber );
        item->setToolTip( sample.raw );
    }

    if ( type.samples.isEmpty() ) {
        auto* item = new QListWidgetItem( tr( "No sample lines saved" ), samples_ );
        item->setFlags( Qt::NoItemFlags );
    }
}

void ErrorAnalyticsDock::onSelectionChanged()
{
    const auto rows = table_->selectionModel()->selectedRows();
    if ( rows.isEmpty() ) {
        return;
    }
    auto* item = table_->item( rows.first().row(), 0 );
    if ( item ) {
        showType( item->data( Qt::UserRole ).toInt() );
    }
}

void ErrorAnalyticsDock::onTypeActivated( QTableWidgetItem* item )
{
    if ( !item ) {
        return;
    }
    auto* countItem = table_->item( item->row(), 0 );
    if ( !countItem ) {
        return;
    }
    const auto index = countItem->data( Qt::UserRole ).toInt();
    if ( index >= 0 && index < lastResult_.types.size() ) {
        table_->selectRow( item->row() );
        Q_EMIT showEventsRequested( lastResult_.types.at( index ).lineNumbers );
    }
}

void ErrorAnalyticsDock::onBucketClicked( int bucketIndex )
{
    if ( selectedTypeIndex_ < 0 || selectedTypeIndex_ >= lastResult_.types.size() ) {
        return;
    }

    const auto& type = lastResult_.types.at( selectedTypeIndex_ );
    if ( bucketIndex < 0 || bucketIndex >= type.series.size() ) {
        return;
    }

    const auto bucketStart
        = lastResult_.startMs + static_cast<qint64>( bucketIndex ) * lastResult_.stepMs;
    const auto bucketEnd = bucketStart + lastResult_.stepMs;

    QVector<quint32> lines;
    lines.reserve( type.count );
    const auto count = std::min( type.lineNumbers.size(), type.timestamps.size() );
    for ( int i = 0; i < count; ++i ) {
        if ( type.timestamps.at( i ) >= bucketStart && type.timestamps.at( i ) < bucketEnd ) {
            lines.push_back( type.lineNumbers.at( i ) );
        }
    }

    if ( lines.isEmpty() ) {
        QToolTip::showText( QCursor::pos(), tr( "No events in this time bucket" ), this );
        return;
    }

    QToolTip::hideText();
    Q_EMIT showEventsRequested( lines );
}

void ErrorAnalyticsDock::showSelectedEvents()
{
    const auto rows = table_->selectionModel()->selectedRows();
    if ( rows.isEmpty() ) {
        return;
    }
    auto* item = table_->item( rows.first().row(), 0 );
    if ( item ) {
        onTypeActivated( item );
    }
}

void ErrorAnalyticsDock::onSampleActivated( QListWidgetItem* item )
{
    if ( !item || !( item->flags() & Qt::ItemIsEnabled ) ) {
        return;
    }
    Q_EMIT jumpToLineRequested( item->data( Qt::UserRole ).toInt() );
}

void ErrorAnalyticsDock::onOptionsChanged()
{
    if ( currentPath_.isEmpty() ) {
        return;
    }
    analyzeFile( currentPath_, true );
}

void ErrorAnalyticsDock::refresh()
{
    if ( currentPath_.isEmpty() ) {
        return;
    }
    analyzeFile( currentPath_, true );
}

void ErrorAnalyticsDock::setBusy( bool busy )
{
    progressBar_->setVisible( busy );
    refreshButton_->setEnabled( !busy );
    groupCombo_->setEnabled( !busy );
    levelsCombo_->setEnabled( !busy );
    utcCheck_->setEnabled( !busy );
    if ( busy ) {
        progressBar_->setRange( 0, 0 );
    }
}

void ErrorAnalyticsDock::clearView( const QString& message )
{
    if ( showEventsButton_ ) {
        showEventsButton_->setEnabled( false );
    }
    table_->setRowCount( 0 );
    selectionDetails_.clear();
    selectionLabel_->clear();
    samples_->clear();
    samplesTitle_->setText( tr( "Samples" ) );
    chart_->showMessage( message );
}

} // namespace klogg::analytics
