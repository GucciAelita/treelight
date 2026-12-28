#include "treemap.h"
#include "models.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

static constexpr QRgb FolderColor = 0xff6d717a;

Treemap::Treemap(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setMinimumHeight(120);
}

void Treemap::setRoot(Node *root)
{
    m_root = m_view = root;
    m_selected = nullptr;
    m_tiles.clear();
    m_rects.clear();
    m_dirty = true;
    update();
}

static bool isInside(const Node *n, const Node *folder)
{
    for (; n; n = n->parent)
        if (n == folder)
            return true;
    return false;
}

void Treemap::setSelected(Node *n)
{
    m_selected = n;
    if (n && m_view && !isInside(n, m_view)) {
        m_view = m_root;
        m_dirty = true;
        Q_EMIT viewChanged(m_view);
    }
    update();
}

void Treemap::setHighlight(bool on, const std::string &ext)
{
    m_highlight = on;
    m_highlightExt = ext;
    update();
}

void Treemap::zoomTo(Node *n)
{
    if (!n)
        return;
    if (!n->isDir())
        n = n->parent;
    if (!n || n == m_view || n->children.empty())
        return;
    m_view = n;
    m_dirty = true;
    update();
    Q_EMIT viewChanged(m_view);
}

void Treemap::zoomOut()
{
    if (m_view && m_view != m_root)
        zoomTo(m_view->parent);
}

void Treemap::resizeEvent(QResizeEvent *)
{
    m_dirty = true;
}

void Treemap::render()
{
    m_dirty = false;
    m_tiles.clear();
    m_rects.clear();
    const qreal dpr = devicePixelRatioF();
    m_image = QImage(size() * dpr, QImage::Format_RGB32);
    m_image.fill(QColor(32, 34, 38));
    if (m_view && m_view->alloc > 0)
        layout(m_view, QRectF(0, 0, m_image.width(), m_image.height()), {}, 0.45, 0);
    m_image.setDevicePixelRatio(dpr);
}

// Cushion shading after van Wijk and van de Wetering (1999).
static void addRidge(double lo, double hi, double h, double &linear, double &square)
{
    if (hi - lo <= 0)
        return;
    linear += 4 * h * (hi + lo) / (hi - lo);
    square -= 4 * h / (hi - lo);
}

void Treemap::shade(const QRectF &r, const Surface &s, QRgb color)
{
    const int x0 = std::max(0, int(std::lround(r.left()))), x1 = std::min(m_image.width(), int(std::lround(r.right())));
    const int y0 = std::max(0, int(std::lround(r.top()))), y1 = std::min(m_image.height(), int(std::lround(r.bottom())));
    const float lx = -0.0976f, ly = -0.1952f, lz = 0.9759f; // light from the upper left
    const float red = qRed(color), green = qGreen(color), blue = qBlue(color);
    for (int y = y0; y < y1; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(m_image.scanLine(y));
        const float ny = float(-(2 * s.y2 * (y + 0.5) + s.y1));
        for (int x = x0; x < x1; ++x) {
            const float nx = float(-(2 * s.x2 * (x + 0.5) + s.x1));
            const float cosine = (nx * lx + ny * ly + lz) / std::sqrt(nx * nx + ny * ny + 1.0f);
            const float light = 0.28f + 0.84f * std::max(0.0f, cosine);
            line[x] = qRgb(std::min(255.0f, red * light), std::min(255.0f, green * light), std::min(255.0f, blue * light));
        }
    }
}

// Squarified layout (Bruls, Huizing, van Wijk) keeps tiles close to square.
void Treemap::layout(Node *n, const QRectF &r, Surface s, double height, int depth)
{
    if (depth > 0) {
        addRidge(r.left(), r.right(), height, s.x1, s.x2);
        addRidge(r.top(), r.bottom(), height, s.y1, s.y2);
    }
    m_rects[n] = r;

    if (!n->isDir() || n->children.empty() || r.width() < 3 || r.height() < 3) {
        const QRgb color = n->isDir() ? FolderColor : (m_color ? m_color(extensionOf(n->name)) : FolderColor);
        shade(r, s, color);
        m_tiles.push_back({r, n});
        return;
    }

    std::vector<Node *> items;
    items.reserve(n->children.size());
    uint64_t total = 0;
    for (Node *c : n->children) {
        if (c->alloc) {
            items.push_back(c);
            total += c->alloc;
        }
    }
    if (!total) {
        shade(r, s, FolderColor);
        m_tiles.push_back({r, n});
        return;
    }
    std::sort(items.begin(), items.end(), [](const Node *a, const Node *b) { return a->alloc > b->alloc; });
    const double scale = r.width() * r.height() / double(total);
    const double childHeight = height * 0.78;

    QRectF rest = r;
    size_t i = 0;
    while (i < items.size()) {
        const double side = std::min(rest.width(), rest.height());
        const double first = items[i]->alloc * scale;
        if (side <= 0.5 || first < 0.6) { // too small to tell apart
            shade(rest, s, FolderColor);
            m_tiles.push_back({rest, n});
            break;
        }
        auto worst = [side](double sum, double big, double small) {
            return std::max(side * side * big / (sum * sum), sum * sum / (side * side * small));
        };
        double sum = first, score = worst(first, first, first);
        size_t j = i + 1;
        for (; j < items.size(); ++j) {
            const double a = items[j]->alloc * scale;
            const double next = worst(sum + a, first, a);
            if (next > score)
                break;
            sum += a;
            score = next;
        }
        const double thick = sum / side;
        const bool column = rest.width() >= rest.height();
        double at = column ? rest.top() : rest.left();
        for (size_t k = i; k < j; ++k) {
            const double len = items[k]->alloc * scale / thick;
            const QRectF cell = column ? QRectF(rest.left(), at, thick, len) : QRectF(at, rest.top(), len, thick);
            layout(items[k], cell, s, childHeight, depth + 1);
            at += len;
        }
        if (column)
            rest.setLeft(rest.left() + thick);
        else
            rest.setTop(rest.top() + thick);
        i = j;
    }
}

void Treemap::paintEvent(QPaintEvent *)
{
    if (m_dirty || m_image.size() != size() * devicePixelRatioF())
        render();
    QPainter p(this);
    p.drawImage(0, 0, m_image);
    const qreal dpr = devicePixelRatioF();
    auto logical = [dpr](const QRectF &r) { return QRectF(r.x() / dpr, r.y() / dpr, r.width() / dpr, r.height() / dpr); };

    if (m_highlight) {
        for (const Tile &t : m_tiles)
            if (t.node->isDir() || extensionOf(t.node->name) != m_highlightExt)
                p.fillRect(logical(t.rect), QColor(10, 10, 12, 190));
    }

    // names on tiles that have room for them
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 0.9);
    p.setFont(f);
    const QFontMetrics fm(f);
    for (const Tile &t : m_tiles) {
        const QRectF r = logical(t.rect);
        if (r.width() < 70 || r.height() < fm.height() + 6 || t.node->isDir())
            continue;
        QString text = fm.elidedText(decode(t.node->name), Qt::ElideMiddle, int(r.width()) - 8);
        if (r.height() >= 2 * fm.height() + 8)
            text += QLatin1Char('\n') + formatSize(t.node->alloc);
        p.setPen(QColor(0, 0, 0, 170));
        p.drawText(r.translated(1, 1), Qt::AlignCenter, text);
        p.setPen(Qt::white);
        p.drawText(r, Qt::AlignCenter, text);
    }

    if (m_selected) {
        auto it = m_rects.find(m_selected);
        if (it != m_rects.end()) {
            const QRectF r = logical(it->second);
            p.setPen(QPen(Qt::black, 4));
            p.drawRect(r.adjusted(2, 2, -2, -2));
            p.setPen(QPen(Qt::white, 2));
            p.drawRect(r.adjusted(2, 2, -2, -2));
        }
    }
    if (!m_view) {
        p.setPen(QColor(170, 170, 175));
        p.drawText(rect(), Qt::AlignCenter, tr("Pick a drive or folder above and press Scan"));
    }
}

Node *Treemap::nodeAt(const QPointF &pos) const
{
    const QPointF px = pos * devicePixelRatioF();
    for (const Tile &t : m_tiles)
        if (t.rect.contains(px))
            return t.node;
    return nullptr;
}

void Treemap::mousePressEvent(QMouseEvent *e)
{
    Node *n = nodeAt(e->position());
    if (!n)
        return;
    setSelected(n);
    Q_EMIT clicked(n);
    if (e->button() == Qt::RightButton)
        Q_EMIT menuRequested(n, e->globalPosition().toPoint());
}

void Treemap::mouseMoveEvent(QMouseEvent *e)
{
    Q_EMIT hovered(nodeAt(e->position()));
}

void Treemap::leaveEvent(QEvent *)
{
    Q_EMIT hovered(nullptr);
}

// Zoom one folder level at a time, toward whatever is under the pointer.
static Node *stepToward(Node *n, const Node *view)
{
    while (n && n->parent != view)
        n = n->parent;
    return n;
}

void Treemap::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton)
        if (Node *n = stepToward(nodeAt(e->position()), m_view))
            zoomTo(n);
}

void Treemap::wheelEvent(QWheelEvent *e)
{
    if (e->angleDelta().y() > 0) {
        Node *n = stepToward(nodeAt(e->position()), m_view);
        if (n && n->isDir())
            zoomTo(n);
    } else if (e->angleDelta().y() < 0) {
        zoomOut();
    }
    e->accept();
}
