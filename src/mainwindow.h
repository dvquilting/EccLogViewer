#pragma once

#include "source.h"

#include <QMainWindow>
#include <QMap>
#include <QPointer>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QSplitter;
class QTableView;
class QThread;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;
class ChartWidget;
class EventModel;
class LiveWatcher;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    void setSourceFile(const QString& file);          // empty = live system
    void setScreenshotPath(const QString& path) { screenshot_ = path; }

protected:
    void closeEvent(QCloseEvent*) override;

private:
    void reload();
    void onLoaded(int gen, LoadResult* res);
    void applyFilters();
    void rebuildView();
    void fillSummary();
    void updateDetail();
    void updateStatus();
    void openFile();
    void useLiveSource();
    void exportCsv();
    void onSummaryChanged(QTreeWidgetItem* item);
    QString selectedKey() const;

    // UI
    QComboBox* cmbShow_ = nullptr;
    QComboBox* cmbRange_ = nullptr;
    QTreeWidget* summary_ = nullptr;
    ChartWidget* chart_ = nullptr;
    QTableView* table_ = nullptr;
    EventModel* model_ = nullptr;
    QPlainTextEdit* details_ = nullptr;
    QSplitter* mainSplit_ = nullptr;
    QSplitter* topSplit_ = nullptr;
    QLabel* srcLabel_ = nullptr;
    QLabel* countLabel_ = nullptr;
    QAction* actRefresh_ = nullptr;

    // Data
    QVector<EccEvent> all_;
    QVector<EdacCounter> counters_;
    QVector<int> candidates_;
    struct LocStat { QString name; qint64 count = 0; qint64 first = 0, last = 0; int color = 0; };
    QVector<LocStat> locs_;
    QMap<QString, int> locColor_;
    QString locFilter_;
    QString sourceFile_;
    QString sourceName_;
    QStringList notes_;
    qint64 oldestMs_ = 0;
    bool loaded_ = false;

    // Loading
    LiveWatcher* watcher_ = nullptr;
    QTimer* debounce_ = nullptr;
    QPointer<QThread> loader_;
    int gen_ = 0;
    bool loading_ = false;
    bool reloadPending_ = false;
    bool fillingSummary_ = false;
    QString screenshot_;
};
