#pragma once

#include "scanner.h"

#include <QImage>
#include <QWidget>

#include <functional>
#include <unordered_map>

// Cushion treemap: every file is a shaded tile whose area is its space on disk.
class Treemap : public QWidget
{
    Q_OBJECT
public:
    explicit Treemap(QWidget *parent = nullptr);

    void setRoot(Node *root); // nullptr clears
    void setColorFunction(std::function<QRgb(const std::string &)> f) { m_color = std::move(f); }
    void setSelected(Node *n);
    void setHighlight(bool on, const std::string &ext);
    void zoomTo(Node *n);
    void zoomOut();
    Node *shownRoot() const { return m_view; }

Q_SIGNALS:
    void clicked(Node *n);
    void hovered(Node *n);
    void menuRequested(Node *n, const QPoint &globalPos);
    void viewChanged(Node *n);

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void leaveEvent(QEvent *) override;

private:
    struct Surface {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    };
    struct Tile {
        QRectF rect;
        Node *node;
    };
    void render();
    void layout(Node *n, const QRectF &r, Surface s, double height, int depth);
    void shade(const QRectF &r, const Surface &s, QRgb color);
    Node *nodeAt(const QPointF &pos) const;

    Node *m_root = nullptr;
    Node *m_view = nullptr;
    Node *m_selected = nullptr;
    bool m_highlight = false;
    std::string m_highlightExt;
    bool m_dirty = true;
    QImage m_image;
    std::vector<Tile> m_tiles;
    std::unordered_map<const Node *, QRectF> m_rects;
    std::function<QRgb(const std::string &)> m_color;
};
