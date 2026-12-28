#include "models.h"

#include <QApplication>
#include <QDateTime>
#include <QFile>
#include <QLocale>
#include <QMimeDatabase>
#include <QPainter>
#include <QStyle>

#include <algorithm>
#include <cstring>
#include <fnmatch.h>
#include <functional>

QString formatSize(uint64_t bytes)
{
    return QLocale().formattedDataSize(qint64(bytes), 1, QLocale::DataSizeTraditionalFormat);
}
QString formatCount(uint64_t n)
{
    return QLocale().toString(qulonglong(n));
}
QString formatDate(int64_t secs)
{
    return secs ? QDateTime::fromSecsSinceEpoch(secs).toString(QStringLiteral("yyyy-MM-dd HH:mm")) : QString();
}
QString decode(const std::string &raw)
{
    return QFile::decodeName(QByteArray::fromStdString(raw));
}

QIcon iconFor(const Node *n)
{
    static QHash<QString, QIcon> cache;
    const QString key = n->isDir() ? QStringLiteral("/") : decode(extensionOf(n->name));
    auto it = cache.constFind(key);
    if (it != cache.constEnd())
        return *it;
    QIcon icon;
    if (n->isDir()) {
        icon = QIcon::fromTheme(QStringLiteral("folder"), qApp->style()->standardIcon(QStyle::SP_DirIcon));
    } else {
        const auto type = QMimeDatabase().mimeTypeForFile(QStringLiteral("x") + key, QMimeDatabase::MatchExtension);
        icon = QIcon::fromTheme(type.iconName(), QIcon::fromTheme(type.genericIconName(), qApp->style()->standardIcon(QStyle::SP_FileIcon)));
    }
    cache.insert(key, icon);
    return icon;
}

static QVariant alignRight()
{
    return int(Qt::AlignRight | Qt::AlignVCenter);
}

static int depthOf(const Node *n)
{
    int d = 0;
    while ((n = n->parent))
        ++d;
    return d;
}

static QColor depthColor(int depth)
{
    static const QColor colors[] = {{76, 175, 80}, {66, 133, 244}, {240, 173, 46}, {171, 104, 219}, {229, 99, 107}, {38, 176, 190}};
    return colors[depth % 6];
}

// ---- TreeModel ----

void TreeModel::setRoot(Node *root)
{
    beginResetModel();
    m_root = root;
    if (m_root)
        sortNode(m_root);
    endResetModel();
}

QModelIndex TreeModel::indexFor(Node *n, int column) const
{
    if (!n)
        return {};
    return createIndex(n == m_root ? 0 : int(n->row), column, n);
}

QModelIndex TreeModel::index(int row, int column, const QModelIndex &parent) const
{
    if (column < 0 || column >= ColumnCount || row < 0)
        return {};
    if (!parent.isValid())
        return (m_root && row == 0) ? createIndex(0, column, m_root) : QModelIndex();
    Node *p = node(parent);
    return row < int(p->children.size()) ? createIndex(row, column, p->children[row]) : QModelIndex();
}

QModelIndex TreeModel::parent(const QModelIndex &child) const
{
    Node *n = node(child);
    if (!n || n == m_root)
        return {};
    return indexFor(n->parent);
}

int TreeModel::rowCount(const QModelIndex &parent) const
{
    if (!parent.isValid())
        return m_root ? 1 : 0;
    return parent.column() == 0 ? int(node(parent)->children.size()) : 0;
}

bool TreeModel::hasChildren(const QModelIndex &parent) const
{
    return rowCount(parent) > 0;
}

QVariant TreeModel::data(const QModelIndex &index, int role) const
{
    const Node *n = node(index);
    if (!n)
        return {};
    const int col = index.column();
    const double fraction = !n->parent ? 1.0 : (n->parent->alloc ? double(n->alloc) / double(n->parent->alloc) : 0.0);
    switch (role) {
    case Qt::DisplayRole:
        switch (col) {
        case Name: {
            QString s = decode(n->name);
            if (n->flags & Node::OtherDrive)
                s += tr("  (other drive, not counted)");
            else if (n->flags & Node::Unreadable)
                s += tr("  (no permission)");
            else if (n->flags & Node::HardlinkCopy)
                s += tr("  (hard link, counted elsewhere)");
            else if (n->flags & Node::Link)
                s += tr("  (link)");
            return s;
        }
        case Size:
            return formatSize(n->size);
        case Allocated:
            return formatSize(n->alloc);
        case Items:
            return n->isDir() ? formatCount(uint64_t(n->files) + n->folders) : QString();
        case Files:
            return n->isDir() ? formatCount(n->files) : QString();
        case Folders:
            return n->isDir() ? formatCount(n->folders) : QString();
        case Modified:
            return formatDate(n->mtime);
        default:
            return {};
        }
    case Qt::DecorationRole:
        return col == Name ? QVariant(iconFor(n)) : QVariant();
    case Qt::TextAlignmentRole:
        return (col >= Size && col <= Folders) ? alignRight() : QVariant();
    case FractionRole:
        return col == Percent ? QVariant(fraction) : QVariant();
    case ColorRole:
        return depthColor(depthOf(n));
    }
    return {};
}

QVariant TreeModel::headerData(int section, Qt::Orientation o, int role) const
{
    if (o != Qt::Horizontal)
        return {};
    static const char *names[] = {"Folder", "% of Parent", "Size", "Allocated", "Items", "Files", "Folders", "Modified"};
    if (role == Qt::DisplayRole)
        return tr(names[section]);
    if (role == Qt::ToolTipRole && section == Allocated)
        return tr("Space taken on disk");
    if (role == Qt::ToolTipRole && section == Modified)
        return tr("For folders: the newest change anywhere inside");
    return {};
}

void TreeModel::sortNode(Node *n)
{
    auto less = [this](const Node *a, const Node *b) {
        switch (m_column) {
        case Name:
            return qstricmp(a->name.c_str(), b->name.c_str()) < 0;
        case Size:
            return a->size < b->size;
        case Items:
            return uint64_t(a->files) + a->folders < uint64_t(b->files) + b->folders;
        case Files:
            return a->files < b->files;
        case Folders:
            return a->folders < b->folders;
        case Modified:
            return a->mtime < b->mtime;
        default:
            return a->alloc < b->alloc;
        }
    };
    if (m_order == Qt::AscendingOrder)
        std::stable_sort(n->children.begin(), n->children.end(), less);
    else
        std::stable_sort(n->children.begin(), n->children.end(), [&](const Node *a, const Node *b) { return less(b, a); });
    for (uint32_t i = 0; i < n->children.size(); ++i) {
        n->children[i]->row = i;
        if (!n->children[i]->children.empty())
            sortNode(n->children[i]);
    }
}

void TreeModel::sort(int column, Qt::SortOrder order)
{
    m_column = column;
    m_order = order;
    if (!m_root)
        return;
    Q_EMIT layoutAboutToBeChanged();
    const QModelIndexList before = persistentIndexList();
    sortNode(m_root);
    QModelIndexList after;
    for (const QModelIndex &i : before)
        after << indexFor(node(i), i.column());
    changePersistentIndexList(before, after);
    Q_EMIT layoutChanged();
}

void TreeModel::remove(Node *n)
{
    Node *p = n ? n->parent : nullptr;
    if (!p)
        return;
    const int row = int(n->row);
    beginRemoveRows(indexFor(p), row, row);
    p->children.erase(p->children.begin() + row);
    for (size_t i = row; i < p->children.size(); ++i)
        p->children[i]->row = uint32_t(i);
    for (Node *a = p; a; a = a->parent) {
        a->size -= std::min(a->size, n->size);
        a->alloc -= std::min(a->alloc, n->alloc);
        a->files -= n->isDir() ? n->files : 1;
        a->folders -= n->isDir() ? n->folders + 1 : 0;
    }
    endRemoveRows();
    delete n;
    Q_EMIT layoutAboutToBeChanged();
    Q_EMIT layoutChanged();
}

// ---- ExtModel ----

void ExtModel::build(const Node *root)
{
    beginResetModel();
    std::unordered_map<std::string, ExtStat> map;
    std::function<void(const Node *)> walk = [&](const Node *n) {
        if (n->isDir()) {
            for (const Node *c : n->children)
                walk(c);
            return;
        }
        ExtStat &s = map[extensionOf(n->name)];
        s.size += n->size;
        s.alloc += n->alloc;
        s.files++;
    };
    if (root)
        walk(root);
    m_rows.clear();
    m_total = 0;
    for (auto &kv : map) {
        kv.second.ext = kv.first;
        m_total += kv.second.alloc;
        m_rows.push_back(kv.second);
    }
    // the biggest types get their own colour, the long tail is grey
    static const QRgb palette[] = {0xff4f8ef7, 0xffef5b5b, 0xff47c266, 0xfff2c037, 0xffb678f0, 0xff2fc4cf, 0xfff5873b, 0xffef6fb3,
                                   0xffa5cf3a, 0xff7d86f2, 0xffc99a6b, 0xff35b39a, 0xffd9d266, 0xffd0524f, 0xff6fb7ff, 0xff9ddf9a};
    std::sort(m_rows.begin(), m_rows.end(), [](const ExtStat &a, const ExtStat &b) { return a.alloc > b.alloc; });
    if (!root)
        m_colors.clear();
    const bool fresh = m_colors.empty();
    for (size_t i = 0; i < m_rows.size(); ++i) {
        if (fresh)
            m_colors[m_rows[i].ext] = i < 16 ? palette[i] : 0xff8b8f97;
        m_rows[i].color = QColor::fromRgb(colorFor(m_rows[i].ext));
    }
    sortRows();
    endResetModel();
}

QRgb ExtModel::colorFor(const std::string &ext) const
{
    auto it = m_colors.find(ext);
    return it == m_colors.end() ? 0xff8b8f97 : it->second;
}

QVariant ExtModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return {};
    const ExtStat &s = m_rows[index.row()];
    const int col = index.column();
    switch (role) {
    case Qt::DisplayRole:
        switch (col) {
        case Extension:
            return s.ext.empty() ? tr("(none)") : decode(s.ext);
        case Type: {
            if (s.ext.empty())
                return tr("No extension");
            const auto t = QMimeDatabase().mimeTypeForFile(QStringLiteral("x") + decode(s.ext), QMimeDatabase::MatchExtension);
            return t.isDefault() ? tr("%1 file").arg(decode(s.ext.substr(1)).toUpper()) : t.comment();
        }
        case Size:
            return formatSize(s.size);
        case Allocated:
            return formatSize(s.alloc);
        case Files:
            return formatCount(s.files);
        default:
            return {};
        }
    case Qt::DecorationRole:
        return col == Extension ? QVariant(s.color) : QVariant();
    case Qt::TextAlignmentRole:
        return col >= Size ? alignRight() : QVariant();
    case FractionRole:
        return col == Percent ? QVariant(m_total ? double(s.alloc) / double(m_total) : 0.0) : QVariant();
    case ColorRole:
        return s.color;
    }
    return {};
}

QVariant ExtModel::headerData(int section, Qt::Orientation o, int role) const
{
    static const char *names[] = {"Extension", "File Type", "Percent", "Size", "Allocated", "Files"};
    if (o == Qt::Horizontal && role == Qt::DisplayRole)
        return tr(names[section]);
    return {};
}

void ExtModel::sortRows()
{
    auto less = [this](const ExtStat &a, const ExtStat &b) {
        switch (m_column) {
        case Extension:
        case Type:
            return a.ext < b.ext;
        case Size:
            return a.size < b.size;
        case Files:
            return a.files < b.files;
        default:
            return a.alloc < b.alloc;
        }
    };
    if (m_order == Qt::AscendingOrder)
        std::stable_sort(m_rows.begin(), m_rows.end(), less);
    else
        std::stable_sort(m_rows.begin(), m_rows.end(), [&](const ExtStat &a, const ExtStat &b) { return less(b, a); });
}

void ExtModel::sort(int column, Qt::SortOrder order)
{
    beginResetModel();
    m_column = column;
    m_order = order;
    sortRows();
    endResetModel();
}

// ---- FileModel ----

void FileModel::clear()
{
    beginResetModel();
    m_rows.clear();
    m_matches = 0;
    m_bytes = 0;
    endResetModel();
}

// Space separates terms that must all match; | separates alternatives. A term
// with * or ? is a wildcard pattern for the whole name, otherwise it matches any
// part of it.
void FileModel::search(Node *root, const QString &query, bool fullPath)
{
    struct Term {
        QString text;
        QByteArray raw;
        bool wild;
    };
    std::vector<std::vector<Term>> groups;
    for (const QString &alternative : query.split(QLatin1Char('|'), Qt::SkipEmptyParts)) {
        std::vector<Term> terms;
        for (const QString &t : alternative.split(QLatin1Char(' '), Qt::SkipEmptyParts))
            terms.push_back({t, QFile::encodeName(t), t.contains(QLatin1Char('*')) || t.contains(QLatin1Char('?'))});
        if (!terms.empty())
            groups.push_back(std::move(terms));
    }
    auto matchesAll = [](const std::vector<Term> &terms, const std::string &hay) {
        QString decoded; // only needed for non-ASCII case folding
        for (const Term &t : terms) {
            if (t.wild) {
                if (fnmatch(t.raw.constData(), hay.c_str(), FNM_CASEFOLD) != 0)
                    return false;
            } else if (!strcasestr(hay.c_str(), t.raw.constData())) {
                if (decoded.isNull())
                    decoded = decode(hay);
                if (!decoded.contains(t.text, Qt::CaseInsensitive))
                    return false;
            }
        }
        return true;
    };

    std::vector<Node *> found;
    uint64_t bytes = 0;
    std::function<void(Node *, const std::string &)> walk = [&](Node *n, const std::string &folder) {
        for (Node *c : n->children) {
            if (c->isDir()) {
                walk(c, fullPath ? folder + c->name + '/' : folder);
                continue;
            }
            bool ok = groups.empty();
            if (!ok) {
                const std::string hay = fullPath ? folder + c->name : c->name;
                ok = std::any_of(groups.begin(), groups.end(), [&](const auto &g) { return matchesAll(g, hay); });
            }
            if (ok) {
                found.push_back(c);
                bytes += c->alloc;
            }
        }
    };
    beginResetModel();
    if (root) {
        std::string base = root->name;
        if (base.back() != '/')
            base += '/';
        walk(root, base);
    }
    m_total = root ? root->alloc : 0;
    m_matches = found.size();
    m_bytes = bytes;
    if (found.size() > Limit) {
        std::nth_element(found.begin(), found.begin() + Limit, found.end(), [](const Node *a, const Node *b) { return a->alloc > b->alloc; });
        found.resize(Limit);
    }
    m_rows = std::move(found);
    sortRows();
    endResetModel();
}

void FileModel::sortRows()
{
    auto less = [this](const Node *a, const Node *b) {
        switch (m_column) {
        case Name:
            return qstricmp(a->name.c_str(), b->name.c_str()) < 0;
        case Size:
            return a->size < b->size;
        case Modified:
            return a->mtime < b->mtime;
        case Folder:
            return a->parent->path() < b->parent->path();
        default:
            return a->alloc < b->alloc;
        }
    };
    if (m_order == Qt::AscendingOrder)
        std::stable_sort(m_rows.begin(), m_rows.end(), less);
    else
        std::stable_sort(m_rows.begin(), m_rows.end(), [&](const Node *a, const Node *b) { return less(b, a); });
}

void FileModel::sort(int column, Qt::SortOrder order)
{
    beginResetModel();
    m_column = column;
    m_order = order;
    sortRows();
    endResetModel();
}

QVariant FileModel::data(const QModelIndex &index, int role) const
{
    const Node *n = node(index);
    if (!n)
        return {};
    const int col = index.column();
    switch (role) {
    case Qt::DisplayRole:
        switch (col) {
        case Name:
            return decode(n->name);
        case Size:
            return formatSize(n->size);
        case Allocated:
            return formatSize(n->alloc);
        case Modified:
            return formatDate(n->mtime);
        case Folder:
            return decode(n->parent->path());
        default:
            return {};
        }
    case Qt::DecorationRole:
        return col == Name ? QVariant(iconFor(n)) : QVariant();
    case Qt::TextAlignmentRole:
        return (col == Size || col == Allocated) ? alignRight() : QVariant();
    case FractionRole:
        return col == Percent ? QVariant(m_total ? double(n->alloc) / double(m_total) : 0.0) : QVariant();
    case ColorRole:
        return depthColor(0);
    }
    return {};
}

QVariant FileModel::headerData(int section, Qt::Orientation o, int role) const
{
    static const char *names[] = {"File Name", "% of Scan", "Size", "Allocated", "Modified", "Folder"};
    if (o == Qt::Horizontal && role == Qt::DisplayRole)
        return tr(names[section]);
    return {};
}

// ---- BarDelegate ----

void BarDelegate::paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    const QVariant v = index.data(FractionRole);
    if (!v.isValid()) {
        QStyledItemDelegate::paint(p, option, index);
        return;
    }
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);
    opt.text.clear();
    QStyle *style = opt.widget ? opt.widget->style() : qApp->style();
    style->drawControl(QStyle::CE_ItemViewItem, &opt, p, opt.widget);

    const double f = std::clamp(v.toDouble(), 0.0, 1.0);
    const QRect r = option.rect.adjusted(3, 2, -3, -2);
    QColor color = index.data(ColorRole).value<QColor>();
    p->save();
    QColor track = option.palette.color(QPalette::Text);
    track.setAlpha(22);
    p->fillRect(r, track);
    color.setAlpha(165);
    p->fillRect(QRectF(r.x(), r.y(), r.width() * f, r.height()), color);
    p->setPen(option.palette.color((option.state & QStyle::State_Selected) ? QPalette::HighlightedText : QPalette::Text));
    p->drawText(r, Qt::AlignCenter, QLocale().toString(f * 100.0, 'f', 1) + QStringLiteral(" %"));
    p->restore();
}
