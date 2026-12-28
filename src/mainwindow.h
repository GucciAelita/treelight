#pragma once

#include "models.h"
#include "treemap.h"

#include <QElapsedTimer>
#include <QMainWindow>
#include <QTimer>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSplitter;
class QTabWidget;
class QTableView;
class QThread;
class QTreeView;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    void scan(const QString &path);
    void showFileView();

Q_SIGNALS:
    void scanFinished();

protected:
    void closeEvent(QCloseEvent *e) override;

private:
    void buildUi();
    void fillDrives();
    void stopScan();
    void finishScan(Node *root, double seconds);
    void updateSpaceLabel(const QString &path);
    void refreshFiles();
    void refreshDerived();
    void showInTree(Node *n);
    void showMenu(Node *n, const QPoint &pos);
    void removeNode(Node *n, bool permanently);
    Node *currentNode() const;
    void exportCsv();

    std::unique_ptr<Node> m_root;
    std::unique_ptr<ScanProgress> m_progress;
    QThread *m_thread = nullptr;
    QElapsedTimer m_clock;
    QTimer m_tick, m_searchDelay;
    uint64_t m_expected = 0;
    QString m_summary;

    TreeModel *m_tree;
    ExtModel *m_ext;
    FileModel *m_files;

    QComboBox *m_drive;
    QPushButton *m_scanButton;
    QLabel *m_space, *m_status, *m_fileInfo, *m_zoomLabel;
    QProgressBar *m_bar;
    QTabWidget *m_tabs;
    QTreeView *m_treeView, *m_extView;
    QTableView *m_fileView;
    QLineEdit *m_search;
    QCheckBox *m_fullPath;
    Treemap *m_map;
    QPushButton *m_zoomOut;
    QSplitter *m_vertical, *m_horizontal;
};
