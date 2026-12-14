/*
 * Error analytics for klogg.
 *
 * This module is part of a klogg fork and is distributed under the terms of
 * the GNU General Public License v3 or later, like the rest of klogg.
 */

#include "errorchartwidget.h"

#include "erroranalytics.h"

#include <QFontMetrics>
#include <QMouseEvent>
#include <QToolTip>
#include <QLinearGradient>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>

#include <algorithm>
#include <cmath>

namespace klogg::analytics {

namespace {

int niceMaximum( int value )
{
    if ( value <= 0 ) {
        return 1;
    }
    const auto exponent = static_cast<int>( std::floor( std::log10( static_cast<double>( value ) ) ) );
    const auto base = static_cast<int>( std::pow( 10.0, exponent ) );
    const auto normalized = static_cast<double>( value ) / static_cast<double>( base );
    const auto nice = normalized <= 1.0 ? 1 : normalized <= 2.0 ? 2 : normalized <= 5.0 ? 5 : 10;
    return nice * base;
}

QString elided( const QFontMetrics& metrics, const QString& text, int width )
{
    return metrics.elidedText( text, Qt::ElideRight, width );
}

} // namespace

ErrorChartWidget::ErrorChartWidget( QWidget* parent )
    : QWidget( parent )
{
    setMinimumHeight( 150 );
    setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Preferred );
    setMouseTracking( true );
}

void ErrorChartWidget::setSeries( const QVector<int>& counts, qint64 startMs, qint64 stepMs,
                                  const QString& title, const QColor& color, bool utc )
{
    counts_ = counts;
    startMs_ = startMs;
    stepMs_ = stepMs;
    title_ = title;
    color_ = color;
    utc_ = utc;
    message_.clear();
    update();
}

void ErrorChartWidget::showMessage( const QString& message )
{
    counts_.clear();
    title_.clear();
    message_ = message;
    update();
}

QSize ErrorChartWidget::sizeHint() const
{
    return QSize( 480, 190 );
}

QSize ErrorChartWidget::minimumSizeHint() const
{
    return QSize( 240, 140 );
}

QRect ErrorChartWidget::plotArea() const
{
    return QRect( 46, 28, std::max( 0, width() - 60 ), std::max( 0, height() - 54 ) );
}

int ErrorChartWidget::bucketAt( const QPoint& position ) const
{
    const auto plot = plotArea();
    if ( counts_.isEmpty() || !plot.contains( position ) || plot.width() <= 0 ) {
        return -1;
    }

    const auto index = static_cast<int>( static_cast<qint64>( position.x() - plot.left() )
                                         * counts_.size() / plot.width() );
    return std::max( 0, std::min( counts_.size() - 1, index ) );
}

QString ErrorChartWidget::tooltipFor( int index ) const
{
    const auto start = startMs_ + static_cast<qint64>( index ) * stepMs_;
    const auto end = start + stepMs_;
    auto text = QStringLiteral( "%1 — %2\n%3 events" )
                    .arg( formatTimestamp( start, true, utc_ ),
                          formatTimestamp( end, true, utc_ ) )
                    .arg( counts_.at( index ) );
    if ( counts_.at( index ) > 0 ) {
        text += QStringLiteral( "\n" ) + tr( "Click to show these events" );
    }
    return text;
}

void ErrorChartWidget::mouseMoveEvent( QMouseEvent* event )
{
    const auto index = bucketAt( event->pos() );
    if ( index != hoveredBucket_ ) {
        hoveredBucket_ = index;
        update();
        if ( index >= 0 ) {
            QToolTip::showText( event->globalPos(), tooltipFor( index ), this );
        }
        else {
            QToolTip::hideText();
        }
    }
    QWidget::mouseMoveEvent( event );
}

void ErrorChartWidget::mousePressEvent( QMouseEvent* event )
{
    if ( event->button() == Qt::LeftButton ) {
        const auto index = bucketAt( event->pos() );
        if ( index >= 0 ) {
            Q_EMIT bucketClicked( index );
            event->accept();
            return;
        }
    }
    QWidget::mousePressEvent( event );
}

void ErrorChartWidget::leaveEvent( QEvent* event )
{
    hoveredBucket_ = -1;
    QToolTip::hideText();
    update();
    QWidget::leaveEvent( event );
}

void ErrorChartWidget::paintEvent( QPaintEvent* event )
{
    Q_UNUSED( event );

    QPainter painter( this );
    painter.setRenderHint( QPainter::Antialiasing, true );

    const auto background = palette().color( QPalette::Window );
    const auto foreground = palette().color( QPalette::WindowText );
    const auto muted = palette().color( QPalette::Mid );
    const auto grid = palette().color( QPalette::Midlight );

    painter.fillRect( rect(), background );

    if ( counts_.isEmpty() ) {
        painter.setPen( muted );
        painter.drawText( rect().adjusted( 16, 16, -16, -16 ), Qt::AlignCenter | Qt::TextWordWrap,
                          message_.isEmpty() ? QStringLiteral( "No data" ) : message_ );
        return;
    }

    const auto plot = plotArea();
    if ( plot.width() <= 20 || plot.height() <= 20 ) {
        return;
    }

    const auto left = plot.left();
    const auto top = plot.top();
    const auto plotWidth = plot.width();
    const auto plotHeight = plot.height();
    const auto right = left + plotWidth;
    const auto bottom = top + plotHeight;
    const auto bucketCount = counts_.size();
    const auto slot = static_cast<double>( plotWidth ) / static_cast<double>( bucketCount );

    auto maximum = 0;
    for ( const auto value : counts_ ) {
        maximum = std::max( maximum, value );
    }
    const auto yMaximum = niceMaximum( maximum );

    painter.setFont( font() );
    const QFontMetrics metrics( font() );

    // Title.
    painter.setPen( foreground );
    auto title = title_;
    painter.drawText( QRect( left, 4, plotWidth, 20 ), Qt::AlignLeft | Qt::AlignVCenter,
                      elided( metrics, title, plotWidth ) );

    // Horizontal grid and labels.
    for ( int tick = 0; tick <= 2; ++tick ) {
        const auto value = yMaximum * tick / 2;
        const auto y = bottom - static_cast<int>( plotHeight * tick / 2.0 );
        painter.setPen( QPen( grid, 1 ) );
        painter.drawLine( left, y, right, y );

        painter.setPen( muted );
        painter.drawText( QRect( 0, y - 9, left - 8, 18 ), Qt::AlignRight | Qt::AlignVCenter,
                          QString::number( value ) );
    }

    // Axis line.
    painter.setPen( QPen( muted, 1 ) );
    painter.drawLine( left, bottom, right, bottom );

    const auto xForIndex = [ & ]( int index ) {
        return left + static_cast<int>( ( index + 0.5 ) * slot );
    };
    const auto yForValue = [ & ]( int value ) {
        return bottom - static_cast<int>( ( static_cast<double>( value ) / yMaximum ) * plotHeight );
    };

    // Area under the line.
    QPainterPath area;
    area.moveTo( xForIndex( 0 ), bottom );
    for ( int i = 0; i < bucketCount; ++i ) {
        area.lineTo( xForIndex( i ), yForValue( counts_.at( i ) ) );
    }
    area.lineTo( xForIndex( bucketCount - 1 ), bottom );
    area.closeSubpath();

    auto fillColor = color_;
    fillColor.setAlpha( 70 );
    QLinearGradient gradient( 0, top, 0, bottom );
    gradient.setColorAt( 0.0, fillColor );
    auto fade = color_;
    fade.setAlpha( 4 );
    gradient.setColorAt( 1.0, fade );
    painter.setPen( Qt::NoPen );
    painter.setBrush( gradient );
    painter.drawPath( area );

    // Line.
    QPainterPath line;
    line.moveTo( xForIndex( 0 ), yForValue( counts_.at( 0 ) ) );
    for ( int i = 1; i < bucketCount; ++i ) {
        line.lineTo( xForIndex( i ), yForValue( counts_.at( i ) ) );
    }
    painter.setBrush( Qt::NoBrush );
    painter.setPen( QPen( color_, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin ) );
    painter.drawPath( line );

    if ( hoveredBucket_ >= 0 && hoveredBucket_ < bucketCount ) {
        auto highlight = palette().color( QPalette::Highlight );
        highlight.setAlpha( 32 );
        const auto x = left + static_cast<int>( hoveredBucket_ * slot );
        painter.fillRect( QRect( x, top, std::max( 1, static_cast<int>( slot ) ), plotHeight ),
                          highlight );
    }

    if ( bucketCount <= 60 ) {
        painter.setPen( QPen( color_, 1 ) );
        painter.setBrush( color_ );
        for ( int i = 0; i < bucketCount; ++i ) {
            if ( counts_.at( i ) == 0 ) {
                continue;
            }
            painter.drawEllipse( QPointF( xForIndex( i ), yForValue( counts_.at( i ) ) ), 2.5,
                                 2.5 );
        }
    }

    // X labels.
    painter.setPen( muted );
    const auto labelCount = std::min( 5, bucketCount );
    const auto multiDay = bucketCount > 0 && stepMs_ * bucketCount > 12LL * 60 * 60 * 1000;
    for ( int i = 0; i < labelCount; ++i ) {
        const auto index = labelCount == 1
                               ? 0
                               : static_cast<int>( std::lround(
                                     static_cast<double>( i * ( bucketCount - 1 ) )
                                     / static_cast<double>( labelCount - 1 ) ) );
        const auto x = xForIndex( index );
        const auto label
            = formatBucketLabel( startMs_ + static_cast<qint64>( index ) * stepMs_, stepMs_, multiDay,
                               utc_ );
        const auto textWidth = metrics.horizontalAdvance( label );
        auto textX = x - textWidth / 2;
        textX = std::max( left - 4, std::min( right - textWidth + 4, textX ) );
        painter.drawText( QRect( textX, bottom + 6, textWidth + 4, 18 ),
                          Qt::AlignLeft | Qt::AlignVCenter, label );
    }
}

} // namespace klogg::analytics
