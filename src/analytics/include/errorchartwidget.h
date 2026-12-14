/*
 * Error analytics for klogg.
 *
 * This module is part of a klogg fork and is distributed under the terms of
 * the GNU General Public License v3 or later, like the rest of klogg.
 */

#pragma once

#include <QColor>
#include <QMouseEvent>
#include <QString>
#include <QVector>
#include <QWidget>

namespace klogg::analytics {

class ErrorChartWidget : public QWidget {
    Q_OBJECT

  public:
    explicit ErrorChartWidget( QWidget* parent = nullptr );

    void setSeries( const QVector<int>& counts, qint64 startMs, qint64 stepMs,
                    const QString& title, const QColor& color, bool utc = true );
    void showMessage( const QString& message );

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

  Q_SIGNALS:
    void bucketClicked( int bucketIndex );

  protected:
    void mouseMoveEvent( QMouseEvent* event ) override;
    void mousePressEvent( QMouseEvent* event ) override;
    void leaveEvent( QEvent* event ) override;

  protected:
    void paintEvent( QPaintEvent* event ) override;

  private:
    QRect plotArea() const;
    int bucketAt( const QPoint& position ) const;
    QString tooltipFor( int index ) const;

    QVector<int> counts_;
    qint64 startMs_ = 0;
    qint64 stepMs_ = 0;
    QString title_;
    QString message_;
    QColor color_ = QColor( 225, 29, 72 );
    bool utc_ = true;
    int hoveredBucket_ = -1;
};

} // namespace klogg::analytics
