#pragma once

#include "scanner.h"

#include <QAbstractItemModel>
#include <QColor>
#include <QHash>
#include <QIcon>
#include <QStyledItemDelegate>

#include <unordered_map>

QString formatSize(uint64_t bytes);
QString formatCount(uint64_t n);
QString formatDate(int64_t secs);
QString decode(const std::string &raw);
QIcon iconFor(const Node *n);

enum { FractionRole = Qt::UserRole, ColorRole };

// Folder tree, the "Tree View" tab.
class TreeModel : public QAbstractItemModel
{
    Q_OBJECT
public:
    enum Column { Name, Percent, Size, Allocated, Items, Files, Folders, Modified, ColumnCount };
    using QAbstractItemModel::QAbstractItemModel;

    void setRoot(Node *root);
    Node *node(const QModelIndex &i) const { return i.isValid() ? static_cast<Node *>(i.internalPointer()) : nullptr; }
    QModelIndex indexFor(Node *n, int column = 0) const;
    // Takes the node out of the tree, fixes all totals and frees it.
    void remove(Node *n);

    QModelIndex index(int row, int column, const QModelIndex &parent = {}) const override;
    QModelIndex parent(const QModelIndex &child) const override;
    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &) const override { return ColumnCount; }
    bool hasChildren(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;
    void sort(int column, Qt::SortOrder order) override;

private:
    void sortNode(Node *n);
    Node *m_root = nullptr;
    int m_column = Allocated;
    Qt::SortOrder m_order = Qt::DescendingOrder;
};

struct ExtStat {
    std::string ext;
    uint64_t size = 0, alloc = 0, files = 0;
    QColor color;
};

// File types panel.
class ExtModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    enum Column { Extension, Type, Percent, Size, Allocated, Files, ColumnCount };
    using QAbstractTableModel::QAbstractTableModel;

    void build(const Node *root);
    const ExtStat &at(int row) const { return m_rows[row]; }
    QRgb colorFor(const std::string &ext) const;

    int rowCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : int(m_rows.size()); }
    int columnCount(const QModelIndex &) const override { return ColumnCount; }
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;
    void sort(int column, Qt::SortOrder order) override;

private:
    void sortRows();
    std::vector<ExtStat> m_rows;
    std::unordered_map<std::string, QRgb> m_colors;
    uint64_t m_total = 0;
    int m_column = Allocated;
    Qt::SortOrder m_order = Qt::DescendingOrder;
};

// Largest files and search results, the "File View" tab.
class FileModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    enum Column { Name, Percent, Size, Allocated, Modified, Folder, ColumnCount };
    using QAbstractTableModel::QAbstractTableModel;
    static constexpr size_t Limit = 10000;

    void search(Node *root, const QString &query, bool fullPath);
    void clear();
    Node *node(const QModelIndex &i) const { return i.isValid() ? m_rows[i.row()] : nullptr; }
    size_t matches() const { return m_matches; }
    uint64_t matchedBytes() const { return m_bytes; }

    int rowCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : int(m_rows.size()); }
    int columnCount(const QModelIndex &) const override { return ColumnCount; }
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;
    void sort(int column, Qt::SortOrder order) override;

private:
    void sortRows();
    std::vector<Node *> m_rows;
    size_t m_matches = 0;
    uint64_t m_bytes = 0, m_total = 0;
    int m_column = Allocated;
    Qt::SortOrder m_order = Qt::DescendingOrder;
};

// Draws the "% of parent" bars.
class BarDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
};
