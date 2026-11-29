#include "mainwindow.h"

#include "chartwidget.h"
#include "eventmodel.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QSettings>
#include <QSplitter>
#include <QStatusBar>
#include <QStyle>
#include <QTableView>
#include <QThread>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <QDate>

#include <algorithm>
#include <iterator>
#include <memory>

static const int kRangeDays[] = {0, 1, 7, 30, 90, 365};

static QIcon swatch(const QColor& c) {
    QPixmap pm(12, 12);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.fillRect(1, 1, 10, 10, c);
    return QIcon(pm);
}

static QString dateText(qint64 ms) {
    return ms ? QDateTime::fromMSecsSinceEpoch(ms).toString(QStringLiteral("yyyy-MM-dd")) : QString();
}

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle(tr("ECC Memory Error Log Viewer"));

    // Toolbar
    QToolBar* tb = addToolBar(tr("Main"));
    tb->setObjectName(QStringLiteral("mainToolbar"));
    tb->setMovable(false);
    tb->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    actRefresh_ = tb->addAction(style()->standardIcon(QStyle::SP_BrowserReload), tr("Refresh"), this, &MainWindow::reload);
    actRefresh_->setShortcut(QKeySequence::Refresh);
    actRefresh_->setToolTip(tr("Reload (F5)"));
    tb->addAction(style()->standardIcon(QStyle::SP_ComputerIcon), liveSourceLabel(), this, &MainWindow::useLiveSource)
        ->setToolTip(tr("Read the errors logged on this computer"));
    tb->addAction(style()->standardIcon(QStyle::SP_DialogOpenButton), tr("Open..."), this, &MainWindow::openFile)
        ->setShortcut(QKeySequence::Open);
    tb->addAction(style()->standardIcon(QStyle::SP_DialogSaveButton), tr("Export CSV..."), this, &MainWindow::exportCsv)
        ->setShortcut(QKeySequence::Save);
    tb->addSeparator();
    tb->addWidget(new QLabel(tr(" Show: ")));
    cmbShow_ = new QComboBox;
    cmbShow_->addItems({tr("Memory errors"), tr("All hardware errors")});
    tb->addWidget(cmbShow_);
    tb->addWidget(new QLabel(tr("   Range: ")));
    cmbRange_ = new QComboBox;
    cmbRange_->addItems({tr("All time"), tr("Last 24 hours"), tr("Last 7 days"), tr("Last 30 days"), tr("Last 90 days"),
                         tr("Last 365 days")});
    tb->addWidget(cmbRange_);

    // Summary by location
    summary_ = new QTreeWidget;
    summary_->setColumnCount(4);
    summary_->setHeaderLabels({tr("Location"), tr("Errors"), tr("First seen"), tr("Last seen")});
    summary_->setRootIsDecorated(false);
    summary_->setIndentation(14);
    summary_->setUniformRowHeights(true);
    summary_->header()->setStretchLastSection(false);
    summary_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int c = 1; c < 4; ++c) summary_->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);

    chart_ = new ChartWidget;
    chart_->setEmptyText(tr("Loading..."));

    // Event table
    model_ = new EventModel(this);
    table_ = new QTableView;
    table_->setModel(model_);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setSortingEnabled(true);
    table_->sortByColumn(EventModel::Time, Qt::DescendingOrder);
    table_->setAlternatingRowColors(true);
    table_->setWordWrap(false);
    table_->verticalHeader()->hide();
    table_->verticalHeader()->setDefaultSectionSize(table_->fontMetrics().height() + 6);
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->horizontalHeader()->setSectionsMovable(true);
    const QFontMetrics fm(font());
    auto w = [&](const char* sample) { return fm.horizontalAdvance(QLatin1String(sample)) + 24; };
    table_->setColumnWidth(EventModel::Time, w("2026-11-28 10:17:22"));
    table_->setColumnWidth(EventModel::Severity, w("Uncorrected"));
    table_->setColumnWidth(EventModel::Location, w("Channel A, CS0 xx"));
    table_->setColumnWidth(EventModel::Count, w("Count"));
    table_->setColumnWidth(EventModel::ErrType, w("Correctable ECC (DRAM)"));
    table_->setColumnWidth(EventModel::Address, w("0x0400000113A76B40"));
    table_->setColumnWidth(EventModel::Syndrome, w("0xFE590001"));
    table_->setColumnWidth(EventModel::Bank, w("MCA bank"));
    table_->setColumnWidth(EventModel::EventId, w("Event ID"));
#ifndef Q_OS_WIN
    table_->hideColumn(EventModel::EventId);
#endif

    details_ = new QPlainTextEdit;
    details_->setReadOnly(true);
    details_->setLineWrapMode(QPlainTextEdit::NoWrap);
    details_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));

    topSplit_ = new QSplitter(Qt::Horizontal);
    topSplit_->addWidget(summary_);
    topSplit_->addWidget(chart_);
    topSplit_->setStretchFactor(0, 0);
    topSplit_->setStretchFactor(1, 1);
    topSplit_->setSizes({420, 780});

    mainSplit_ = new QSplitter(Qt::Vertical);
    mainSplit_->addWidget(topSplit_);
    mainSplit_->addWidget(table_);
    mainSplit_->addWidget(details_);
    mainSplit_->setStretchFactor(0, 0);
    mainSplit_->setStretchFactor(1, 3);
    mainSplit_->setStretchFactor(2, 2);
    mainSplit_->setSizes({210, 330, 260});

    auto* central = new QWidget;
    auto* lay = new QVBoxLayout(central);
    lay->setContentsMargins(6, 6, 6, 0);
    lay->addWidget(mainSplit_);
    setCentralWidget(central);

    srcLabel_ = new QLabel;
    countLabel_ = new QLabel;
    statusBar()->addWidget(srcLabel_, 1);
    statusBar()->addPermanentWidget(countLabel_);

    // Behaviour
    connect(cmbShow_, &QComboBox::currentIndexChanged, this, &MainWindow::applyFilters);
    connect(cmbRange_, &QComboBox::currentIndexChanged, this, &MainWindow::applyFilters);
    connect(summary_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* cur) { onSummaryChanged(cur); });
    connect(table_->selectionModel(), &QItemSelectionModel::currentRowChanged, this, &MainWindow::updateDetail);

    debounce_ = new QTimer(this);
    debounce_->setSingleShot(true);
    debounce_->setInterval(3000);
    connect(debounce_, &QTimer::timeout, this, &MainWindow::reload);
    watcher_ = new LiveWatcher(this);
    connect(watcher_, &LiveWatcher::changed, debounce_, qOverload<>(&QTimer::start));

    // Restore layout
    QSettings s;
    if (s.contains(QStringLiteral("geometry"))) restoreGeometry(s.value(QStringLiteral("geometry")).toByteArray());
    else resize(1200, 820);
    if (s.contains(QStringLiteral("mainSplit"))) mainSplit_->restoreState(s.value(QStringLiteral("mainSplit")).toByteArray());
    if (s.contains(QStringLiteral("topSplit"))) topSplit_->restoreState(s.value(QStringLiteral("topSplit")).toByteArray());
    cmbShow_->setCurrentIndex(std::clamp(s.value(QStringLiteral("show"), 0).toInt(), 0, 1));
    cmbRange_->setCurrentIndex(std::clamp(s.value(QStringLiteral("range"), 0).toInt(), 0, int(std::size(kRangeDays)) - 1));

    watcher_->setEnabled(true);
    QTimer::singleShot(0, this, [this] { if (!loaded_ && !loading_) reload(); });
}

MainWindow::~MainWindow() {
    if (loader_) loader_->wait();
}

void MainWindow::closeEvent(QCloseEvent* ev) {
    QSettings s;
    s.setValue(QStringLiteral("geometry"), saveGeometry());
    s.setValue(QStringLiteral("mainSplit"), mainSplit_->saveState());
    s.setValue(QStringLiteral("topSplit"), topSplit_->saveState());
    s.setValue(QStringLiteral("show"), cmbShow_->currentIndex());
    s.setValue(QStringLiteral("range"), cmbRange_->currentIndex());
    QMainWindow::closeEvent(ev);
}

void MainWindow::setSourceFile(const QString& file) {
    sourceFile_ = file;
    locFilter_.clear();
    watcher_->setEnabled(file.isEmpty());
    reload();
}

void MainWindow::reload() {
    if (loading_) { reloadPending_ = true; return; }
    loading_ = true;
    reloadPending_ = false;
    actRefresh_->setEnabled(false);
    updateStatus();
    const int gen = ++gen_;
    const QString file = sourceFile_;
    QThread* t = QThread::create([this, gen, file] {
        auto* res = new LoadResult(loadEvents(file));
        QMetaObject::invokeMethod(this, [this, gen, res] { onLoaded(gen, res); }, Qt::QueuedConnection);
    });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    loader_ = t;
    t->start();
}

void MainWindow::onLoaded(int gen, LoadResult* raw) {
    std::unique_ptr<LoadResult> res(raw);
    loading_ = false;
    actRefresh_->setEnabled(true);
    if (gen != gen_) { reload(); return; }

    all_ = std::move(res->events);
    counters_ = std::move(res->counters);
    sourceName_ = res->sourceName;
    notes_ = res->notes;
    oldestMs_ = res->oldestMs;
    loaded_ = true;

    // Stable colours per location across reloads.
    QStringList names;
    for (const auto& e : all_) names << e.location;
    names.removeDuplicates();
    names.sort();
    for (const QString& n : names)
        if (!locColor_.contains(n)) locColor_.insert(n, int(locColor_.size()));
    for (auto& e : all_) e.color = locColor_.value(e.location);

    applyFilters();
    if (!res->error.isEmpty()) QMessageBox::warning(this, windowTitle(), res->error);

    if (reloadPending_) QTimer::singleShot(0, this, &MainWindow::reload);
    if (!screenshot_.isEmpty()) {
        const QString path = screenshot_;
        screenshot_.clear();
        QTimer::singleShot(400, this, [this, path] {
            grab().save(path);
            qApp->quit();
        });
    }
}

void MainWindow::applyFilters() {
    const bool memOnly = cmbShow_->currentIndex() == 0;
    const int days = kRangeDays[std::clamp(cmbRange_->currentIndex(), 0, int(std::size(kRangeDays)) - 1)];
    const qint64 cutoff = days ? QDateTime::currentMSecsSinceEpoch() - qint64(days) * 86400000 : 0;

    candidates_.clear();
    QMap<QString, LocStat> stats;
    for (int i = 0; i < all_.size(); ++i) {
        const EccEvent& e = all_[i];
        if (memOnly && !e.isMemory) continue;
        if (cutoff && e.utcMs < cutoff) continue;
        candidates_ << i;
        LocStat& s = stats[e.location];
        s.name = e.location;
        s.count += e.count;
        if (e.utcMs && (!s.first || e.utcMs < s.first)) s.first = e.utcMs;
        s.last = std::max(s.last, e.utcMs);
        s.color = e.color;
    }
    locs_ = stats.values();
    std::sort(locs_.begin(), locs_.end(), [](const LocStat& a, const LocStat& b) {
        return a.count != b.count ? a.count > b.count : a.name < b.name;
    });
    fillSummary();
    rebuildView();
}

void MainWindow::fillSummary() {
    fillingSummary_ = true;
    summary_->clear();
    qint64 total = 0, first = 0, last = 0;
    for (const auto& s : locs_) {
        total += s.count;
        if (s.first && (!first || s.first < first)) first = s.first;
        last = std::max(last, s.last);
    }
    auto add = [this](const QString& name, qint64 count, qint64 f, qint64 l, const QIcon& icon, const QVariant& key) {
        auto* it = new QTreeWidgetItem(summary_, {name, QString::number(count), dateText(f), dateText(l)});
        it->setIcon(0, icon);
        it->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        it->setData(0, Qt::UserRole, key);
        return it;
    };
    QTreeWidgetItem* sel = add(tr("All locations"), total, first, last, swatch(QColor(150, 150, 150)), QString());
    for (const auto& s : locs_) {
        QTreeWidgetItem* it = add(s.name, s.count, s.first, s.last, swatch(ChartWidget::color(s.color)), s.name);
        if (s.name == locFilter_) sel = it;
    }
    if (!counters_.isEmpty()) {
        auto* group = new QTreeWidgetItem(summary_, {tr("Kernel EDAC counters (since boot)"), tr("CE / UE")});
        QFont b = group->font(0);
        b.setBold(true);
        group->setFont(0, b);
        group->setFlags(Qt::ItemIsEnabled);
        group->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        for (const auto& c : counters_) {
            auto* it = new QTreeWidgetItem(group, {c.name, QStringLiteral("%1 / %2").arg(c.ce).arg(c.ue)});
            it->setFlags(Qt::ItemIsEnabled);
            it->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            if (c.ue) it->setForeground(1, QColor(200, 30, 30));
            it->setToolTip(0, tr("Corrected / uncorrected errors counted by the kernel since the last boot"));
        }
        group->setExpanded(true);
    }
    if (sel->data(0, Qt::UserRole).toString().isEmpty()) locFilter_.clear();
    summary_->setCurrentItem(sel);
    fillingSummary_ = false;
}

void MainWindow::onSummaryChanged(QTreeWidgetItem* item) {
    if (fillingSummary_ || !item || !(item->flags() & Qt::ItemIsSelectable)) return;
    locFilter_ = item->data(0, Qt::UserRole).toString();
    rebuildView();
}

QString MainWindow::selectedKey() const {
    const int ev = model_->eventIndex(table_->currentIndex().row());
    return ev >= 0 && ev < all_.size() ? all_[ev].key() : QString();
}

void MainWindow::rebuildView() {
    const QString keep = selectedKey();
    QVector<int> rows;
    for (int i : candidates_)
        if (locFilter_.isEmpty() || all_[i].location == locFilter_) rows << i;

    // Chart range
    qint64 minDay = 0, maxDay = 0;
    for (int i : rows) {
        const qint64 d = all_[i].day;
        if (!d) continue;
        if (!minDay || d < minDay) minDay = d;
        maxDay = std::max(maxDay, d);
    }
    const int days = kRangeDays[std::clamp(cmbRange_->currentIndex(), 0, int(std::size(kRangeDays)) - 1)];
    qint64 endDay = maxDay, startDay = minDay;
    if (sourceFile_.isEmpty() || days) endDay = std::max(endDay, QDate::currentDate().toJulianDay());
    if (days > 1) startDay = endDay - days + 1;
    else if (days == 1) startDay = endDay - 1;
    if (!startDay) startDay = endDay;

    model_->setRows(&all_, rows);
    int row = model_->rowForKey(keep);
    if (row < 0 && model_->rowCount() > 0) row = 0;
    if (row >= 0) {
        table_->selectRow(row);
        table_->scrollTo(model_->index(row, 0));
    }
    chart_->setEmptyText(loaded_ ? tr("No errors in the selected range.") : tr("Loading..."));
    chart_->setData(&all_, rows, startDay, endDay);
    updateDetail();
    updateStatus();
}

void MainWindow::updateDetail() {
    const int ev = model_->eventIndex(table_->currentIndex().row());
    if (ev >= 0 && ev < all_.size()) {
        details_->setPlainText(buildDetails(all_[ev]));
        return;
    }
    QString t;
    if (loaded_ && model_->rowCount() == 0) {
        t = tr("No errors to show for the current filters.\n");
        if (!counters_.isEmpty()) t += tr("\nThe kernel's EDAC counters (top left) show errors counted since the last boot.\n");
    }
    if (!notes_.isEmpty()) t += QStringLiteral("\nNotes:\n- ") + notes_.join(QStringLiteral("\n- ")) + QLatin1Char('\n');
    details_->setPlainText(t);
}

void MainWindow::updateStatus() {
    QString src = sourceName_.isEmpty() ? tr("Reading...") : sourceName_;
    if (loading_) src += tr("  -  loading...");
    else if (oldestMs_) src += tr("  -  log covers since %1").arg(dateText(oldestMs_));
    if (!notes_.isEmpty()) src += tr("  -  %n note(s), see details pane", nullptr, int(notes_.size()));
    srcLabel_->setText(src);
    srcLabel_->setToolTip(notes_.join(QStringLiteral("\n\n")));

    qint64 corrected = 0, fatal = 0;
    for (int i : model_->rows()) (all_[i].isFatal ? fatal : corrected) += all_[i].count;
    countLabel_->setText(tr("%1 errors shown (%2 corrected, %3 uncorrected/fatal)").arg(corrected + fatal).arg(corrected).arg(fatal));
}

void MainWindow::openFile() {
    const QString f = QFileDialog::getOpenFileName(this, tr("Open saved log"), QString(), openFileFilter());
    if (!f.isEmpty()) setSourceFile(f);
}

void MainWindow::useLiveSource() { setSourceFile(QString()); }

void MainWindow::exportCsv() {
    if (model_->rowCount() == 0) {
        QMessageBox::information(this, tr("Export"), tr("There are no events to export."));
        return;
    }
    const QString path = QFileDialog::getSaveFileName(this, tr("Export CSV"), QStringLiteral("ecc-errors.csv"),
                                                      tr("CSV files (*.csv);;All files (*)"));
    if (path.isEmpty()) return;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || !writeCsv(f, all_, model_->rows()))
        QMessageBox::critical(this, tr("Export"), tr("Could not write %1: %2").arg(path, f.errorString()));
}
