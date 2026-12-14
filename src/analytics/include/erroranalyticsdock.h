/*
 * Error analytics for klogg.
 *
 * This module is part of a klogg fork and is distributed under the terms of
 * the GNU General Public License v3 or later, like the rest of klogg.
 */

#pragma once

#include <QDockWidget>
#include <QFutureWatcher>

#include <atomic>
#include <memory>

#include "erroranalytics.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QProgressBar;
class QPushButton;
class QResizeEvent;
class QSplitter;
class QTableWidget;
class QTableWidgetItem;

namespace klogg::analytics {

class ErrorChartWidget;

class ErrorAnalyticsDock : public QDockWidget {
    Q_OBJECT

  public:
    explicit ErrorAnalyticsDock( QWidget* parent = nullptr );
    ~ErrorAnalyticsDock() override;

    // Runs analysis for the file, unless it was already analyzed and is unchanged.
    void analyzeFile( const QString& filePath, bool force = false );
    QString currentFile() const;

  Q_SIGNALS:
    void jumpToLineRequested( int lineNumber );
    void showEventsRequested( const QVector<quint32>& lineNumbers );

  protected:
    void resizeEvent( QResizeEvent* event ) override;

  private Q_SLOTS:
    void onAnalysisFinished();
    void onOptionsChanged();
    void onSelectionChanged();
    void onSampleActivated( QListWidgetItem* item );
    void onTypeActivated( QTableWidgetItem* item );
    void showSelectedEvents();
    void onBucketClicked( int bucketIndex );
    void refresh();

  private:
    void buildUi();
    void startAnalysis( const QString& filePath );
    void applyResult( const Result& result );
    void showType( int typeIndex );
    void setBusy( bool busy );
    void clearView( const QString& message );
    void updateSelectionLabel();
    Options currentOptions() const;

    QLabel* fileLabel_ = nullptr;
    QLabel* summaryLabel_ = nullptr;
    QLabel* selectionLabel_ = nullptr;
    QLabel* samplesTitle_ = nullptr;
    QPushButton* showEventsButton_ = nullptr;
    QComboBox* groupCombo_ = nullptr;
    QComboBox* levelsCombo_ = nullptr;
    QCheckBox* utcCheck_ = nullptr;
    QPushButton* refreshButton_ = nullptr;
    QProgressBar* progressBar_ = nullptr;
    QTableWidget* table_ = nullptr;
    ErrorChartWidget* chart_ = nullptr;
    QListWidget* samples_ = nullptr;
    QSplitter* splitter_ = nullptr;
    QString selectionDetails_;

    QFutureWatcher<Result> watcher_;
    std::shared_ptr<std::atomic_bool> cancelToken_;

    QString currentPath_;
    QString pendingPath_;
    qint64 currentMtime_ = 0;
    Result lastResult_;
    bool hasResult_ = false;
    bool running_ = false;
    int selectedTypeIndex_ = -1;
};

} // namespace klogg::analytics
