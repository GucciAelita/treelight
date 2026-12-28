#include "mainwindow.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QSettings>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStorageInfo>
#include <QTabWidget>
#include <QTableView>
#include <QTextStream>
#include <QThread>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

#include <filesystem>
#include <functional>
#include <set>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_tree(new TreeModel(this))
    , m_ext(new ExtModel(this))
    , m_files(new FileModel(this))
{
    setWindowTitle(QStringLiteral("TreeLight"));
    buildUi();
    fillDrives();

    m_tick.setInterval(150);
    connect(&m_tick, &QTimer::timeout, this, [this] {
        if (!m_progress)
            return;
        m_status->setText(tr("Scanning…  %1 files,  %2  (%3 s)")
                              .arg(formatCount(m_progress->files), formatSize(m_progress->alloc))
                              .arg(m_clock.elapsed() / 1000.0, 0, 'f', 1));
        if (m_expected)
            m_bar->setValue(int(std::min<uint64_t>(99, m_progress->alloc * 100 / m_expected)));
    });
    m_searchDelay.setSingleShot(true);
    m_searchDelay.setInterval(250);
    connect(&m_searchDelay, &QTimer::timeout, this, &MainWindow::refreshFiles);

    QSettings s;
    if (!restoreGeometry(s.value(QStringLiteral("geometry")).toByteArray()))
        resize(screen()->availableGeometry().size() * 0.9);
    m_vertical->restoreState(s.value(QStringLiteral("vertical")).toByteArray());
    m_horizontal->restoreState(s.value(QStringLiteral("horizontal")).toByteArray());
}

MainWindow::~MainWindow()
{
    stopScan();
    m_map->setRoot(nullptr);
    m_files->clear();
    m_tree->setRoot(nullptr);
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    QSettings s;
    s.setValue(QStringLiteral("geometry"), saveGeometry());
    s.setValue(QStringLiteral("vertical"), m_vertical->saveState());
    s.setValue(QStringLiteral("horizontal"), m_horizontal->saveState());
    QMainWindow::closeEvent(e);
}

static void setupTable(QTreeView *v)
{
    v->setUniformRowHeights(true);
    v->setSortingEnabled(true);
    v->setAlternatingRowColors(true);
    v->setContextMenuPolicy(Qt::CustomContextMenu);
    v->header()->setStretchLastSection(false);
}

static void fitColumns(QTreeView *view, const QAbstractItemModel *model, const QStringList &samples)
{
    const QFontMetrics fm(view->font());
    for (int i = 0; i < samples.size(); ++i) {
        const QString header = model->headerData(i, Qt::Horizontal, Qt::DisplayRole).toString();
        view->setColumnWidth(i, std::max(fm.horizontalAdvance(header) + 40, fm.horizontalAdvance(samples[i]) + 22));
    }
}

void MainWindow::buildUi()
{
    auto *central = new QWidget(this);
    auto *outer = new QVBoxLayout(central);
    outer->setContentsMargins(6, 6, 6, 0);

    // top bar
    auto *top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("Select:")));
    m_drive = new QComboBox;
    m_drive->setEditable(true);
    m_drive->setInsertPolicy(QComboBox::NoInsert);
    m_drive->setMinimumWidth(280);
    top->addWidget(m_drive);
    auto *browse = new QToolButton;
    browse->setText(tr("Folder…"));
    top->addWidget(browse);
    m_scanButton = new QPushButton(tr("Scan"));
    m_scanButton->setMinimumWidth(100);
    top->addWidget(m_scanButton);
    auto *exportButton = new QToolButton;
    exportButton->setText(tr("Export CSV…"));
    top->addWidget(exportButton);
    top->addStretch();
    m_space = new QLabel;
    m_space->setTextFormat(Qt::RichText);
    top->addWidget(m_space);
    outer->addLayout(top);

    // tree view tab: folder tree and file types side by side
    m_treeView = new QTreeView;
    setupTable(m_treeView);
    m_treeView->setModel(m_tree);
    m_treeView->setItemDelegateForColumn(TreeModel::Percent, new BarDelegate(this));
    m_treeView->header()->setSortIndicator(TreeModel::Allocated, Qt::DescendingOrder);
    fitColumns(m_treeView, m_tree,
               {QString(24, QLatin1Char('n')), QStringLiteral("100.0 %  "), QStringLiteral("1023.9 MB"), QStringLiteral("1023.9 MB"),
                QStringLiteral("9,999,999"), QStringLiteral("9,999,999"), QStringLiteral("999,999"), QStringLiteral("2026-12-28 23:59")});

    m_extView = new QTreeView;
    setupTable(m_extView);
    m_extView->setRootIsDecorated(false);
    m_extView->setModel(m_ext);
    m_extView->setItemDelegateForColumn(ExtModel::Percent, new BarDelegate(this));
    m_extView->header()->setSortIndicator(ExtModel::Allocated, Qt::DescendingOrder);
    fitColumns(m_extView, m_ext,
               {QStringLiteral(".appimage   "), QStringLiteral("Shared library"), QStringLiteral("100.0 %"), QStringLiteral("1023.9 MB"),
                QStringLiteral("1023.9 MB"), QStringLiteral("999,999")});

    m_horizontal = new QSplitter(Qt::Horizontal);
    m_horizontal->addWidget(m_treeView);
    m_horizontal->addWidget(m_extView);
    m_horizontal->setStretchFactor(0, 3);
    m_horizontal->setStretchFactor(1, 1);
    m_horizontal->setSizes({790, 490});

    // file view tab
    auto *filePage = new QWidget;
    auto *fl = new QVBoxLayout(filePage);
    fl->setContentsMargins(0, 4, 0, 0);
    auto *bar = new QHBoxLayout;
    m_search = new QLineEdit;
    m_search->setPlaceholderText(tr("Search file names, e.g.  *.mp4|*.mkv   or   steam shader"));
    m_search->setClearButtonEnabled(true);
    bar->addWidget(m_search, 1);
    m_fullPath = new QCheckBox(tr("Match whole path"));
    bar->addWidget(m_fullPath);
    m_fileInfo = new QLabel;
    bar->addWidget(m_fileInfo);
    fl->addLayout(bar);
    m_fileView = new QTableView;
    m_fileView->setModel(m_files);
    m_fileView->setItemDelegateForColumn(FileModel::Percent, new BarDelegate(this));
    m_fileView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_fileView->setSelectionMode(QAbstractItemView::SingleSelection);
    m_fileView->setShowGrid(false);
    m_fileView->setAlternatingRowColors(true);
    m_fileView->setContextMenuPolicy(Qt::CustomContextMenu);
    m_fileView->verticalHeader()->hide();
    m_fileView->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 8);
    m_fileView->horizontalHeader()->setSortIndicator(FileModel::Allocated, Qt::DescendingOrder);
    m_fileView->setSortingEnabled(true);
    m_fileView->horizontalHeader()->setStretchLastSection(true);
    const QFontMetrics fm(m_fileView->font());
    const QString samples[] = {QString(34, QLatin1Char('n')), QStringLiteral("  100.0 %  "), QStringLiteral("1023.9 MB"), QStringLiteral("1023.9 MB"),
                               QStringLiteral("2026-12-28 23:59")};
    for (int i = 0; i < 5; ++i) {
        const QString header = m_files->headerData(i, Qt::Horizontal, Qt::DisplayRole).toString();
        m_fileView->setColumnWidth(i, std::max(fm.horizontalAdvance(header) + 44, fm.horizontalAdvance(samples[i]) + 24));
    }
    fl->addWidget(m_fileView);

    m_tabs = new QTabWidget;
    m_tabs->addTab(m_horizontal, tr("Tree View"));
    m_tabs->addTab(filePage, tr("File View"));

    // treemap
    auto *mapPage = new QWidget;
    auto *ml = new QVBoxLayout(mapPage);
    ml->setContentsMargins(0, 0, 0, 0);
    ml->setSpacing(2);
    auto *mapBar = new QHBoxLayout;
    m_zoomOut = new QPushButton(tr("Zoom out"));
    m_zoomOut->setEnabled(false);
    mapBar->addWidget(m_zoomOut);
    m_zoomLabel = new QLabel;
    m_zoomLabel->setTextFormat(Qt::PlainText);
    mapBar->addWidget(m_zoomLabel, 1);
    ml->addLayout(mapBar);
    m_map = new Treemap;
    m_map->setColorFunction([this](const std::string &ext) { return m_ext->colorFor(ext); });
    ml->addWidget(m_map, 1);

    m_vertical = new QSplitter(Qt::Vertical);
    m_vertical->addWidget(m_tabs);
    m_vertical->addWidget(mapPage);
    m_vertical->setSizes({430, 330});
    outer->addWidget(m_vertical, 1);
    setCentralWidget(central);

    m_status = new QLabel;
    m_status->setTextFormat(Qt::PlainText);
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    statusBar()->addWidget(m_status, 1);
    m_bar = new QProgressBar;
    m_bar->setMaximumWidth(220);
    m_bar->hide();
    statusBar()->addPermanentWidget(m_bar);

    // wiring
    connect(m_scanButton, &QPushButton::clicked, this, [this] {
        if (m_thread) {
            stopScan();
            m_status->setText(tr("Scan stopped"));
            return;
        }
        const QString typed = m_drive->currentText();
        const int i = m_drive->findText(typed);
        scan(i >= 0 ? m_drive->itemData(i).toString() : typed);
    });
    connect(m_drive->lineEdit(), &QLineEdit::returnPressed, m_scanButton, &QPushButton::click);
    connect(browse, &QToolButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, tr("Folder to scan"), QDir::homePath());
        if (!dir.isEmpty())
            scan(dir);
    });
    connect(exportButton, &QToolButton::clicked, this, &MainWindow::exportCsv);

    connect(m_treeView->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex &i) {
        if (Node *n = m_tree->node(i)) {
            m_map->setSelected(n);
            m_status->setText(decode(n->path()) + QStringLiteral("   —   ") + formatSize(n->alloc));
        }
    });
    connect(m_fileView->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex &i) {
        if (Node *n = m_files->node(i)) {
            m_map->setSelected(n);
            m_status->setText(decode(n->path()) + QStringLiteral("   —   ") + formatSize(n->alloc));
        }
    });
    connect(m_extView->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex &i) {
        m_map->setHighlight(i.isValid(), i.isValid() ? m_ext->at(i.row()).ext : std::string());
    });
    connect(m_extView, &QTreeView::doubleClicked, this, [this](const QModelIndex &i) {
        const std::string ext = m_ext->at(i.row()).ext;
        if (ext.empty())
            return;
        m_search->setText(QLatin1Char('*') + decode(ext));
        showFileView();
    });
    connect(m_treeView, &QTreeView::customContextMenuRequested, this, [this](const QPoint &p) {
        showMenu(m_tree->node(m_treeView->indexAt(p)), m_treeView->viewport()->mapToGlobal(p));
    });
    connect(m_fileView, &QTableView::customContextMenuRequested, this, [this](const QPoint &p) {
        showMenu(m_files->node(m_fileView->indexAt(p)), m_fileView->viewport()->mapToGlobal(p));
    });
    connect(m_fileView, &QTableView::doubleClicked, this, [this](const QModelIndex &i) {
        if (Node *n = m_files->node(i))
            showInTree(n);
    });
    connect(m_search, &QLineEdit::textChanged, this, [this] { m_searchDelay.start(); });
    connect(m_fullPath, &QCheckBox::toggled, this, &MainWindow::refreshFiles);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int i) {
        if (i == 1)
            refreshFiles();
    });

    connect(m_map, &Treemap::clicked, this, [this](Node *n) {
        m_extView->selectionModel()->clear();
        m_map->setHighlight(false, {});
        showInTree(n);
    });
    connect(m_map, &Treemap::hovered, this, [this](Node *n) {
        if (!m_thread)
            m_status->setText(n ? decode(n->path()) + QStringLiteral("   —   ") + formatSize(n->alloc) : m_summary);
    });
    connect(m_map, &Treemap::menuRequested, this, &MainWindow::showMenu);
    connect(m_map, &Treemap::viewChanged, this, [this](Node *n) {
        m_zoomOut->setEnabled(n && n != m_root.get());
        m_zoomLabel->setText(n ? decode(n->path()) : QString());
    });
    connect(m_zoomOut, &QPushButton::clicked, m_map, &Treemap::zoomOut);

    // keyboard
    auto shortcut = [this](const QKeySequence &key, auto fn) {
        auto *a = new QAction(this);
        a->setShortcut(key);
        connect(a, &QAction::triggered, this, fn);
        addAction(a);
    };
    shortcut(Qt::Key_F5, [this] {
        if (m_root && !m_thread)
            scan(decode(m_root->name));
    });
    shortcut(Qt::CTRL | Qt::Key_F, [this] {
        showFileView();
        m_search->setFocus();
    });
    shortcut(Qt::Key_Backspace, [this] {
        if (m_search->hasFocus())
            m_search->backspace();
        else
            m_map->zoomOut();
    });
    shortcut(Qt::CTRL | Qt::Key_C, [this] {
        if (m_search->hasFocus())
            m_search->copy();
        else if (Node *n = currentNode())
            qApp->clipboard()->setText(decode(n->path()));
    });
    // Delete keys only act while a list has focus, never while typing in a box.
    auto deleteKeys = [this](QWidget *view) {
        for (bool permanently : {false, true}) {
            auto *a = new QAction(view);
            a->setShortcut(permanently ? QKeySequence(Qt::SHIFT | Qt::Key_Delete) : QKeySequence(Qt::Key_Delete));
            a->setShortcutContext(Qt::WidgetShortcut);
            connect(a, &QAction::triggered, this, [this, permanently] { removeNode(currentNode(), permanently); });
            view->addAction(a);
        }
    };
    deleteKeys(m_treeView);
    deleteKeys(m_fileView);
}

void MainWindow::fillDrives()
{
    static const QList<QByteArray> ignore{"tmpfs", "devtmpfs", "squashfs", "overlay", "efivarfs", "ramfs", "fuse.portal"};
    std::set<QByteArray> seen;
    QList<QStorageInfo> volumes = QStorageInfo::mountedVolumes();
    std::sort(volumes.begin(), volumes.end(), [](const auto &a, const auto &b) { return a.rootPath().size() < b.rootPath().size(); });
    for (const QStorageInfo &v : volumes) {
        if (!v.isValid() || v.bytesTotal() <= 0 || ignore.contains(v.fileSystemType()) || v.rootPath().startsWith(QLatin1String("/boot"))
            || !seen.insert(v.device()).second)
            continue;
        m_drive->addItem(QStringLiteral("%1   (%2, %3)").arg(v.rootPath(), formatSize(v.bytesTotal()), QString::fromLatin1(v.fileSystemType())), v.rootPath());
    }
    m_drive->addItem(tr("Home folder   (%1)").arg(QDir::homePath()), QDir::homePath());
}

void MainWindow::updateSpaceLabel(const QString &path)
{
    const QStorageInfo v(path);
    if (!v.isValid() || v.bytesTotal() <= 0) {
        m_space->clear();
        return;
    }
    const qint64 used = v.bytesTotal() - v.bytesFree();
    m_space->setText(tr("Total Space: <b>%1</b> &nbsp; Space Used: <b>%2</b> (%3%) &nbsp; Space Free: <b>%4</b>")
                         .arg(formatSize(v.bytesTotal()), formatSize(used))
                         .arg(used * 100 / v.bytesTotal())
                         .arg(formatSize(v.bytesAvailable())));
}

void MainWindow::stopScan()
{
    if (!m_thread)
        return;
    m_progress->cancel = true;
    m_thread->disconnect(this);
    m_thread->wait();
    delete m_thread;
    m_thread = nullptr;
    m_progress.reset();
    m_tick.stop();
    m_bar->hide();
    m_scanButton->setText(tr("Scan"));
}

void MainWindow::scan(const QString &typed)
{
    stopScan();
    QString path = typed.trimmed();
    if (path.startsWith(QLatin1Char('~')))
        path.replace(0, 1, QDir::homePath());
    const QFileInfo info(path);
    if (path.isEmpty() || !info.isDir()) {
        m_status->setText(tr("Not a folder: %1").arg(path));
        return;
    }
    path = info.canonicalFilePath();
    const int known = m_drive->findData(path);
    m_drive->setEditText(known >= 0 ? m_drive->itemText(known) : path);
    updateSpaceLabel(path);

    // nothing may keep pointing into the old tree once it is replaced
    m_map->setHighlight(false, {});
    m_map->setRoot(nullptr);
    m_files->clear();
    m_tree->setRoot(nullptr);
    m_ext->build(nullptr);
    m_root.reset();
    m_zoomOut->setEnabled(false);
    m_zoomLabel->clear();
    m_fileInfo->clear();

    // the progress bar is only meaningful when a whole drive is scanned
    const QStorageInfo v(path);
    m_expected = v.rootPath() == path ? uint64_t(v.bytesTotal() - v.bytesFree()) : 0;
    m_bar->setRange(0, m_expected ? 100 : 0);
    m_bar->setValue(0);
    m_bar->show();

    m_progress = std::make_unique<ScanProgress>();
    ScanProgress *progress = m_progress.get();
    const std::string raw = QFile::encodeName(path).toStdString();
    auto result = std::make_shared<std::unique_ptr<Node>>();
    m_thread = QThread::create([raw, progress, result] { *result = scanTree(raw, *progress); });
    connect(m_thread, &QThread::finished, this, [this, result] { finishScan(result->release(), m_clock.elapsed() / 1000.0); });
    m_scanButton->setText(tr("Stop"));
    m_clock.start();
    m_tick.start();
    m_thread->start();
}

void MainWindow::finishScan(Node *root, double seconds)
{
    const uint64_t unreadable = m_progress ? m_progress->unreadable.load() : 0;
    m_thread->wait();
    m_thread->deleteLater();
    m_thread = nullptr;
    m_progress.reset();
    m_tick.stop();
    m_bar->hide();
    m_scanButton->setText(tr("Scan"));
    if (!root) {
        m_status->setText(tr("Could not read that folder"));
        return;
    }
    m_root.reset(root);
    m_tree->setRoot(root);
    m_ext->build(root);
    m_map->setRoot(root);
    m_treeView->expand(m_tree->indexFor(root));
    m_zoomLabel->setText(decode(root->name));

    m_summary = tr("Scanned %1 files and %2 folders (%3) in %4 s")
                    .arg(formatCount(root->files), formatCount(root->folders), formatSize(root->alloc))
                    .arg(seconds, 0, 'f', 1);
    if (unreadable)
        m_summary += tr("  ·  %1 folders could not be read without admin rights").arg(formatCount(unreadable));
    const QStorageInfo drive(decode(root->name));
    if (m_expected && drive.fileSystemType() == "btrfs" && root->alloc > m_expected)
        m_summary += tr("  ·  more than Space Used, because btrfs compresses and shares data");
    m_status->setText(m_summary);
    if (m_tabs->currentIndex() == 1)
        refreshFiles();
    Q_EMIT scanFinished();
}

void MainWindow::refreshFiles()
{
    if (!m_root)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    m_files->search(m_root.get(), m_search->text(), m_fullPath->isChecked());
    QApplication::restoreOverrideCursor();
    QString info = tr("%1 files, %2").arg(formatCount(m_files->matches()), formatSize(m_files->matchedBytes()));
    if (m_files->matches() > FileModel::Limit)
        info += tr(" (largest %1 shown)").arg(formatCount(FileModel::Limit));
    m_fileInfo->setText(info);
}

void MainWindow::showFileView()
{
    if (m_tabs->currentIndex() == 1)
        refreshFiles();
    else
        m_tabs->setCurrentIndex(1);
}

void MainWindow::showInTree(Node *n)
{
    const QModelIndex i = m_tree->indexFor(n);
    if (!i.isValid())
        return;
    m_tabs->setCurrentIndex(0);
    for (QModelIndex p = i.parent(); p.isValid(); p = p.parent())
        m_treeView->expand(p);
    m_treeView->setCurrentIndex(i);
    m_treeView->scrollTo(i, QAbstractItemView::PositionAtCenter);
}

Node *MainWindow::currentNode() const
{
    if (m_tabs->currentIndex() == 1)
        return m_files->node(m_fileView->currentIndex());
    return m_tree->node(m_treeView->currentIndex());
}

void MainWindow::showMenu(Node *n, const QPoint &pos)
{
    if (!n || !m_root)
        return;
    const QString path = decode(n->path());
    const QString folder = n->isDir() ? path : decode(n->parent->path());
    QMenu menu(this);
    menu.addAction(QIcon::fromTheme(QStringLiteral("document-open")), tr("Open"), this,
                   [path] { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); });
    menu.addAction(QIcon::fromTheme(QStringLiteral("system-file-manager")), tr("Show in file manager"), this, [path, folder] {
        QDBusMessage m = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("/org/freedesktop/FileManager1"),
                                                        QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("ShowItems"));
        m << QStringList{QUrl::fromLocalFile(path).toString()} << QString();
        if (QDBusConnection::sessionBus().call(m).type() == QDBusMessage::ErrorMessage)
            QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
    });
    const QString konsole = QStandardPaths::findExecutable(QStringLiteral("konsole"));
    if (!konsole.isEmpty())
        menu.addAction(QIcon::fromTheme(QStringLiteral("utilities-terminal")), tr("Open terminal here"), this,
                       [konsole, folder] { QProcess::startDetached(konsole, {QStringLiteral("--workdir"), folder}); });
    menu.addSeparator();
    menu.addAction(tr("Copy path\tCtrl+C"), this, [path] { qApp->clipboard()->setText(path); });
    menu.addAction(tr("Show in tree"), this, [this, n] { showInTree(n); });
    menu.addAction(tr("Zoom treemap here"), this, [this, n] { m_map->zoomTo(n); });
    menu.addSeparator();
    menu.addAction(QIcon::fromTheme(QStringLiteral("user-trash")), tr("Move to Trash\tDel"), this, [this, n] { removeNode(n, false); });
    menu.addAction(QIcon::fromTheme(QStringLiteral("edit-delete")), tr("Delete permanently\tShift+Del"), this, [this, n] { removeNode(n, true); });
    menu.exec(pos);
}

// Everything that was computed from the tree has to be rebuilt after a change.
void MainWindow::refreshDerived()
{
    m_ext->build(m_root.get());
    m_map->setRoot(m_root.get());
    m_zoomOut->setEnabled(false);
    m_zoomLabel->setText(decode(m_root->name));
    if (m_tabs->currentIndex() == 1)
        refreshFiles();
    updateSpaceLabel(decode(m_root->name));
}

void MainWindow::removeNode(Node *n, bool permanently)
{
    if (!n || !m_root || m_thread)
        return;
    const std::string raw = n->path();
    const QString path = decode(raw);
    const QByteArray home = QFile::encodeName(QDir::homePath());
    if (n == m_root.get() || isPathUnder(home.toStdString(), raw) || containsMount(raw)) {
        QMessageBox::warning(this, tr("Not allowed"),
                             tr("%1\n\nTreeLight will not delete this: it is the scanned folder, your home folder (or one above it), "
                                "or it has a drive mounted inside it.")
                                 .arg(path));
        return;
    }
    QString what = n->isDir() ? tr("this folder and its %1 files (%2)").arg(formatCount(n->files), formatSize(n->alloc))
                              : tr("this file (%1)").arg(formatSize(n->alloc));
    QMessageBox box(QMessageBox::Warning, permanently ? tr("Delete permanently") : tr("Move to Trash"),
                    (permanently ? tr("Permanently delete %1? This cannot be undone.") : tr("Move %1 to the Trash?")).arg(what) + QStringLiteral("\n\n") + path,
                    QMessageBox::Cancel, this);
    box.setTextFormat(Qt::PlainText);
    QPushButton *go = box.addButton(permanently ? tr("Delete") : tr("Move to Trash"), QMessageBox::DestructiveRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() != go)
        return;

    bool ok = false;
    QString error;
    if (permanently) {
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(raw), ec); // does not follow symlinks
        ok = !ec;
        if (ec)
            error = QString::fromStdString(ec.message());
    } else {
        // Qt needs the data folder to exist, or it can misplace the home Trash.
        const QString data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
        QFile file(path);
        if (data.isEmpty() || !QDir().mkpath(data)) {
            error = tr("No home Trash folder is available");
        } else {
            ok = file.moveToTrash();
            error = file.errorString();
            if (ok && !QFileInfo(file.fileName()).isAbsolute()) {
                ok = false;
                error = tr("The file was moved to an unexpected place: %1").arg(QFileInfo(file.fileName()).absoluteFilePath());
            }
        }
    }
    if (!ok) {
        QMessageBox::warning(this, tr("Could not remove"), path + QStringLiteral("\n\n") + error + tr("\n\nPress F5 to rescan and see what is left."));
        return;
    }
    // drop every pointer into the part that is about to be freed
    m_map->setRoot(nullptr);
    m_files->clear();
    m_tree->remove(n);
    refreshDerived();
    m_status->setText(permanently ? tr("Deleted %1").arg(path) : tr("Moved to Trash: %1  (space is freed when you empty the Trash)").arg(path));
}

void MainWindow::exportCsv()
{
    if (!m_root)
        return;
    const QString file = QFileDialog::getSaveFileName(this, tr("Export to CSV"), QDir::homePath() + QStringLiteral("/treelight.csv"), tr("CSV files (*.csv)"));
    if (file.isEmpty())
        return;
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly)) {
        QMessageBox::warning(this, tr("Export failed"), out.errorString());
        return;
    }
    QTextStream s(&out);
    s << "Path,Size,Allocated,Modified,Files,Folders\n";
    std::function<void(const Node *, const std::string &)> walk = [&](const Node *n, const std::string &path) {
        QString p = decode(path);
        p.replace(QLatin1Char('"'), QLatin1String("\"\""));
        s << '"' << p << "\"," << n->size << ',' << n->alloc << ',' << formatDate(n->mtime) << ',' << n->files << ',' << n->folders << '\n';
        for (const Node *c : n->children)
            walk(c, (path.back() == '/' ? path : path + '/') + c->name);
    };
    walk(m_root.get(), m_root->name);
    s.flush();
    m_status->setText(out.commit() ? tr("Saved %1").arg(file) : tr("Export failed: %1").arg(out.errorString()));
}
