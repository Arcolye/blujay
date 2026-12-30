/*
 * Blujay: custom widgets, row delegate, and drag-and-drop list for the overlay.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/BlujayOverlayWidgets.h>
#include <UI/Qt/Motion.h>
#include <UI/Qt/StringUtils.h>

#include <QAction>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QIcon>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QResizeEvent>
#include <QScrollBar>
#include <QVariantAnimation>
#include <QWheelEvent>
#include <cmath>

namespace Ladybird {

static constexpr int FOLDER_EXPAND_DURATION_MS = Motion::FAST;
static constexpr int FOLDER_COLLAPSE_DURATION_MS = 90;
static constexpr int ROW_REMOVE_DURATION_MS = 90;
static constexpr int ROW_INSERT_DURATION_MS = Motion::FAST;
static constexpr int SAVE_HIGHLIGHT_PULSE_MS = 340;
static constexpr int SCOPE_STEP_DURATION_MS = 110;
static constexpr qreal SCOPE_LIST_SLIDE_PX = 26.0;
static constexpr qreal SCOPE_HEADER_SLIDE_PX = 18.0;
static constexpr qreal FOLDER_REVEAL_DRIFT_PX = 8.0;

static auto const MIME_DESK_TAB = QStringLiteral("application/x-blujay-desk-tab");
static auto const MIME_DESK_FOLDER = QStringLiteral("application/x-blujay-desk-folder");
static auto const MIME_SHELF_ITEM = QStringLiteral("application/x-blujay-shelf-item");

static QColor session_mode_accent(BlujayOverlayColors const& colors, BlujayTabTree::FolderMode mode)
{
    if (mode == BlujayTabTree::FolderMode::Private)
        return blujay_folder_tone_accent(colors, BlujaySessionTone::Private);
    if (mode == BlujayTabTree::FolderMode::Isolated)
        return blujay_folder_tone_accent(colors, BlujaySessionTone::Isolated);
    return blujay_folder_tone_accent(colors, BlujaySessionTone::Normal);
}

static void draw_folder_icon(QPainter& painter, QRectF const& bounds, bool is_collapsed, QColor const& color, qreal stroke_width, qreal fill_alpha, bool draw_open_flap)
{
    qreal const l = bounds.left();
    qreal const r = bounds.right();
    qreal const t = bounds.top();
    qreal const b = bounds.bottom();
    qreal const w = bounds.width();
    qreal const h = bounds.height();
    qreal const rad = min(1.5, min(w, h) * 0.14);
    qreal const tab_end_x = l + w * 0.38;
    qreal const notch_x = l + w * 0.49;
    qreal const notch_y = t + h * 0.19;

    QPainterPath folder;
    folder.moveTo(l, t + rad);
    folder.quadTo(l, t, l + rad, t);
    folder.lineTo(tab_end_x, t);
    folder.lineTo(notch_x, notch_y);
    folder.lineTo(r - rad, notch_y);
    folder.quadTo(r, notch_y, r, notch_y + rad);
    folder.lineTo(r, b - rad);
    folder.quadTo(r, b, r - rad, b);
    folder.lineTo(l + rad, b);
    folder.quadTo(l, b, l, b - rad);
    folder.closeSubpath();

    painter.setPen(QPen(color, stroke_width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(blujay_with_alpha(color, fill_alpha));
    painter.drawPath(folder);
    if (draw_open_flap && !is_collapsed)
        painter.drawLine(QPointF(l + 1.2, t + h * 0.42), QPointF(r - 1.2, t + h * 0.42));
}

BlujayLocationEdit::BlujayLocationEdit(QWidget* parent)
    : NativeTextEditingLineEdit(parent)
{
}

void BlujayLocationEdit::apply_text_editing_command(Web::TextEditingCommand const& command)
{
    if (!command.extend_selection && on_move_selection) {
        using Type = Web::TextEditingCommand::Type;
        if (command.type == Type::MoveDown && on_move_selection(1))
            return;
        if (command.type == Type::MoveUp && on_move_selection(-1))
            return;
    }
    NativeTextEditingLineEdit::apply_text_editing_command(command);
}

void BlujayLocationEdit::keyPressEvent(QKeyEvent* event)
{
    if (event->matches(QKeySequence::Paste) && on_paste) {
        if (auto text = QGuiApplication::clipboard()->text(); !text.isEmpty() && on_paste(text)) {
            event->accept();
            return;
        }
    }
    if (handle_native_text_editing_key(*event))
        return;
#ifdef AK_OS_MACOS
    // Qt reports the physical Control key as Meta on macOS.
    if (event->modifiers() == Qt::MetaModifier && (event->key() == Qt::Key_N || event->key() == Qt::Key_P)) {
        using Type = Web::TextEditingCommand::Type;
        apply_text_editing_command({ event->key() == Qt::Key_N ? Type::MoveDown : Type::MoveUp });
        event->accept();
        return;
    }
    if ((event->modifiers() & ~Qt::ShiftModifier) == Qt::ControlModifier && (event->key() == Qt::Key_Backspace || event->key() == Qt::Key_Delete)) {
        if (event->key() == Qt::Key_Backspace && !isReadOnly() && (hasSelectedText() || cursorPosition() > 0)) {
            if (!hasSelectedText())
                home(true);
            del();
        }
        event->accept();
        return;
    }
#endif
    QLineEdit::keyPressEvent(event);
}

void BlujayLocationEdit::contextMenuEvent(QContextMenuEvent* event)
{
    auto* menu = createStandardContextMenu();
    if (auto* paste_action = menu->findChild<QAction*>(QStringLiteral("edit-paste"), Qt::FindDirectChildrenOnly)) {
        QObject::disconnect(paste_action, &QAction::triggered, this, nullptr);
        connect(paste_action, &QAction::triggered, this, [this] {
            if (on_paste) {
                if (auto text = QGuiApplication::clipboard()->text(); !text.isEmpty() && on_paste(text))
                    return;
            }
            paste();
        });
    }
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->popup(event->globalPos());
}

static bool is_vector_keycap_symbol(QChar ch)
{
    switch (ch.unicode()) {
    case 0x2190: // ←
    case 0x2191: // ↑
    case 0x2192: // →
    case 0x2193: // ↓
    case 0x2197: // ↗
    case 0x21B3: // ↳
    case 0x21B4: // ↴
    case 0x21B5: // ↵
    case 0x21C4: // ⇄
    case 0x25CF: // ●
    case 0x2605: // ★
    case 0x266A: // ♪
        return true;
    default:
        return false;
    }
}

static qreal vector_symbol_scale(QFont const& font, QFontMetrics const& metrics)
{
    int px = font.pixelSize() > 0 ? font.pixelSize() : metrics.height();
    return clamp(static_cast<qreal>(px) / 11.0, 0.75, 1.6);
}

static qreal vector_symbol_advance(QChar ch, qreal scale)
{
    switch (ch.unicode()) {
    case 0x2191: // ↑
    case 0x2193: // ↓
        return 8.0 * scale;
    case 0x2197: // ↗
    case 0x21B3: // ↳
    case 0x21B4: // ↴
    case 0x266A: // ♪
        return 9.5 * scale;
    case 0x25CF: // ●
        return 7.5 * scale;
    case 0x2605: // ★
        return 10.5 * scale;
    case 0x21C4: // ⇄
        return 11.5 * scale;
    default: // ←, →, ↵
        return 10.5 * scale;
    }
}

static bool contains_vector_keycap_symbol(QString const& text)
{
    for (QChar ch : text) {
        if (is_vector_keycap_symbol(ch))
            return true;
    }
    return false;
}

qreal blujay_measure_vector_symbol_text(QString const& text, QFont const& font, QFontMetrics const& metrics)
{
    if (!contains_vector_keycap_symbol(text))
        return static_cast<qreal>(metrics.horizontalAdvance(text));

    qreal const scale = vector_symbol_scale(font, metrics);
    qreal total = 0.0;
    QString run;
    bool prev_was_symbol = false;

    auto flush_run = [&]() {
        if (run.isEmpty())
            return;
        if (prev_was_symbol && !run.front().isSpace())
            total += 1.0 * scale;
        total += static_cast<qreal>(metrics.horizontalAdvance(run));
        prev_was_symbol = false;
        run.clear();
    };

    for (QChar ch : text) {
        if (is_vector_keycap_symbol(ch)) {
            bool had_non_space_text = !run.isEmpty() && !run.back().isSpace();
            flush_run();
            if (prev_was_symbol)
                total += 1.5 * scale;
            else if (had_non_space_text)
                total += 1.0 * scale;
            total += vector_symbol_advance(ch, scale);
            prev_was_symbol = true;
        } else {
            run.append(ch);
        }
    }
    flush_run();
    return total;
}

static void draw_vector_keycap_symbol(QPainter& painter, QChar ch, QPointF center, qreal scale, QColor const& color)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(color, max(1.2, 1.35 * scale), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);

    qreal const cx = center.x();
    qreal const cy = center.y();

    switch (ch.unicode()) {
    case 0x2190: { // ←
        qreal const dx = 3.8 * scale;
        qreal const hd = 2.6 * scale;
        painter.drawLine(QPointF(cx + dx, cy), QPointF(cx - dx, cy));
        QPainterPath head;
        head.moveTo(cx - dx + hd, cy - hd);
        head.lineTo(cx - dx, cy);
        head.lineTo(cx - dx + hd, cy + hd);
        painter.drawPath(head);
        break;
    }
    case 0x2192: { // →
        qreal const dx = 3.8 * scale;
        qreal const hd = 2.6 * scale;
        painter.drawLine(QPointF(cx - dx, cy), QPointF(cx + dx, cy));
        QPainterPath head;
        head.moveTo(cx + dx - hd, cy - hd);
        head.lineTo(cx + dx, cy);
        head.lineTo(cx + dx - hd, cy + hd);
        painter.drawPath(head);
        break;
    }
    case 0x2191: { // ↑
        qreal const dy = 3.8 * scale;
        qreal const hd = 2.3 * scale;
        painter.drawLine(QPointF(cx, cy + dy), QPointF(cx, cy - dy));
        QPainterPath head;
        head.moveTo(cx - hd, cy - dy + hd);
        head.lineTo(cx, cy - dy);
        head.lineTo(cx + hd, cy - dy + hd);
        painter.drawPath(head);
        break;
    }
    case 0x2193: { // ↓
        qreal const dy = 3.8 * scale;
        qreal const hd = 2.3 * scale;
        painter.drawLine(QPointF(cx, cy - dy), QPointF(cx, cy + dy));
        QPainterPath head;
        head.moveTo(cx - hd, cy + dy - hd);
        head.lineTo(cx, cy + dy);
        head.lineTo(cx + hd, cy + dy - hd);
        painter.drawPath(head);
        break;
    }
    case 0x2197: { // ↗
        qreal const d = 3.1 * scale;
        qreal const arm = 3.2 * scale;
        painter.drawLine(QPointF(cx - d, cy + d), QPointF(cx + d, cy - d));
        QPainterPath head;
        head.moveTo(cx + d - arm, cy - d);
        head.lineTo(cx + d, cy - d);
        head.lineTo(cx + d, cy - d + arm);
        painter.drawPath(head);
        break;
    }
    case 0x21B3: { // ↳
        qreal const left_x = cx - 2.9 * scale;
        qreal const right_x = cx + 3.2 * scale;
        qreal const top_y = cy - 3.0 * scale;
        qreal const base_y = cy + 1.2 * scale;
        qreal const hd = 2.1 * scale;
        QPainterPath stem;
        stem.moveTo(left_x, top_y);
        stem.lineTo(left_x, base_y);
        stem.lineTo(right_x, base_y);
        painter.drawPath(stem);
        QPainterPath head;
        head.moveTo(right_x - hd, base_y - hd);
        head.lineTo(right_x, base_y);
        head.lineTo(right_x - hd, base_y + hd);
        painter.drawPath(head);
        break;
    }
    case 0x21B4: { // ↴
        qreal const left_x = cx - 3.0 * scale;
        qreal const right_x = cx + 1.4 * scale;
        qreal const top_y = cy - 2.6 * scale;
        qreal const bottom_y = cy + 3.2 * scale;
        qreal const hd = 2.1 * scale;
        QPainterPath stem;
        stem.moveTo(left_x, top_y);
        stem.lineTo(right_x, top_y);
        stem.lineTo(right_x, bottom_y);
        painter.drawPath(stem);
        QPainterPath head;
        head.moveTo(right_x - hd, bottom_y - hd);
        head.lineTo(right_x, bottom_y);
        head.lineTo(right_x + hd, bottom_y - hd);
        painter.drawPath(head);
        break;
    }
    case 0x21B5: { // ↵
        qreal const dx = 3.6 * scale;
        qreal const top_y = cy - 3.0 * scale;
        qreal const base_y = cy + 1.2 * scale;
        qreal const hd = 2.3 * scale;
        QPainterPath stem;
        stem.moveTo(cx + dx, top_y);
        stem.lineTo(cx + dx, base_y);
        stem.lineTo(cx - dx, base_y);
        painter.drawPath(stem);
        QPainterPath head;
        head.moveTo(cx - dx + hd, base_y - hd);
        head.lineTo(cx - dx, base_y);
        head.lineTo(cx - dx + hd, base_y + hd);
        painter.drawPath(head);
        break;
    }
    case 0x21C4: { // ⇄
        qreal const dx = 3.8 * scale;
        qreal const dy = 2.2 * scale;
        qreal const hd = 1.8 * scale;
        painter.drawLine(QPointF(cx - dx, cy - dy), QPointF(cx + dx, cy - dy));
        QPainterPath top_head;
        top_head.moveTo(cx + dx - hd, cy - dy - hd);
        top_head.lineTo(cx + dx, cy - dy);
        top_head.lineTo(cx + dx - hd, cy - dy + hd);
        painter.drawPath(top_head);

        painter.drawLine(QPointF(cx + dx, cy + dy), QPointF(cx - dx, cy + dy));
        QPainterPath bottom_head;
        bottom_head.moveTo(cx - dx + hd, cy + dy - hd);
        bottom_head.lineTo(cx - dx, cy + dy);
        bottom_head.lineTo(cx - dx + hd, cy + dy + hd);
        painter.drawPath(bottom_head);
        break;
    }
    case 0x25CF: { // ●
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawEllipse(QPointF(cx, cy), 2.6 * scale, 2.6 * scale);
        break;
    }
    case 0x2605: { // ★
        QPainterPath star;
        qreal const outer_r = 4.3 * scale;
        qreal const inner_r = 1.9 * scale;
        for (int i = 0; i < 10; ++i) {
            double angle = -M_PI / 2.0 + i * (M_PI / 5.0);
            qreal r = (i % 2 == 0) ? outer_r : inner_r;
            QPointF pt(cx + std::cos(angle) * r, cy + std::sin(angle) * r);
            if (i == 0)
                star.moveTo(pt);
            else
                star.lineTo(pt);
        }
        star.closeSubpath();
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawPath(star);
        break;
    }
    case 0x266A: { // ♪
        qreal const stem_x = cx + 0.6 * scale;
        qreal const top_y = cy - 3.6 * scale;
        qreal const note_y = cy + 2.2 * scale;
        painter.drawLine(QPointF(stem_x, note_y), QPointF(stem_x, top_y));
        QPainterPath flag;
        flag.moveTo(stem_x, top_y);
        flag.quadTo(stem_x + 3.0 * scale, top_y + 0.6 * scale, stem_x + 2.4 * scale, top_y + 3.0 * scale);
        painter.drawPath(flag);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawEllipse(QPointF(stem_x - 1.7 * scale, note_y + 0.4 * scale), 2.1 * scale, 1.6 * scale);
        break;
    }
    default:
        break;
    }

    painter.restore();
}

void blujay_draw_vector_symbol_text(QPainter& painter, QRectF const& rect, Qt::Alignment alignment, QString const& text, QFont const& font, QFontMetrics const& metrics, QColor const& color)
{
    painter.setFont(font);
    painter.setPen(color);

    if (!contains_vector_keycap_symbol(text)) {
        painter.drawText(rect, alignment, text);
        return;
    }

    qreal const scale = vector_symbol_scale(font, metrics);
    qreal const total_width = blujay_measure_vector_symbol_text(text, font, metrics);
    qreal x = rect.left();
    if (alignment & Qt::AlignHCenter)
        x = rect.center().x() - total_width / 2.0;
    else if (alignment & Qt::AlignRight)
        x = rect.right() - total_width;

    QString run;
    bool prev_was_symbol = false;

    auto flush_run = [&]() {
        if (run.isEmpty())
            return;
        if (prev_was_symbol && !run.front().isSpace())
            x += 1.0 * scale;
        qreal const run_width = static_cast<qreal>(metrics.horizontalAdvance(run));
        painter.drawText(QRectF(x, rect.top(), run_width + 2.0, rect.height()), Qt::AlignVCenter | Qt::AlignLeft, run);
        x += run_width;
        prev_was_symbol = false;
        run.clear();
    };

    for (QChar ch : text) {
        if (is_vector_keycap_symbol(ch)) {
            bool had_non_space_text = !run.isEmpty() && !run.back().isSpace();
            flush_run();
            if (prev_was_symbol)
                x += 1.5 * scale;
            else if (had_non_space_text)
                x += 1.0 * scale;
            qreal const adv = vector_symbol_advance(ch, scale);
            draw_vector_keycap_symbol(painter, ch, QPointF(x + adv / 2.0, rect.center().y()), scale, color);
            x += adv;
            prev_was_symbol = true;
        } else {
            run.append(ch);
        }
    }
    flush_run();
}

KeycapHintBar::KeycapHintBar(QWidget* parent)
    : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFixedHeight(26);
}

void KeycapHintBar::set_hints(Vector<KeycapHint> hints)
{
    m_hints = AK::move(hints);
    update();
}

void KeycapHintBar::set_colors(BlujayOverlayColors const& colors)
{
    m_colors = colors;
    update();
}

void KeycapHintBar::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    QFont key_font = font();
    key_font.setPixelSize(11);
    key_font.setWeight(QFont::DemiBold);
    QFontMetrics key_metrics(key_font);

    QFont label_font = font();
    label_font.setPixelSize(12);
    label_font.setWeight(QFont::Normal);
    QFontMetrics label_metrics(label_font);

    auto key_bg = blujay_with_alpha(m_colors.text, m_colors.is_dark ? 0.08 : 0.06);
    auto key_border = blujay_with_alpha(m_colors.text, m_colors.is_dark ? 0.18 : 0.16);
    auto key_text = blujay_with_alpha(m_colors.text, 0.88);
    auto label_text = m_colors.muted_text;

    int x = 0;
    int const cy = height() / 2;
    constexpr int key_height = 20;

    for (auto const& hint : m_hints) {
        int key_width = max(22, static_cast<int>(std::ceil(blujay_measure_vector_symbol_text(hint.key, key_font, key_metrics))) + 12);
        int label_width = static_cast<int>(std::ceil(blujay_measure_vector_symbol_text(hint.label, label_font, label_metrics)));
        int item_width = key_width + 6 + label_width;
        if (x > 0 && x + item_width > width())
            break;

        QRectF cap_rect(x + 0.5, cy - key_height / 2.0 + 0.5, key_width - 1.0, key_height - 1.0);
        painter.setPen(QPen(key_border, 1.0));
        painter.setBrush(key_bg);
        painter.drawRoundedRect(cap_rect, 5.0, 5.0);

        blujay_draw_vector_symbol_text(painter, cap_rect, Qt::AlignCenter, hint.key, key_font, key_metrics, key_text);
        blujay_draw_vector_symbol_text(painter, QRectF(x + key_width + 6, 0, label_width + 2, height()), Qt::AlignVCenter | Qt::AlignLeft, hint.label, label_font, label_metrics, label_text);

        x += item_width + 16;
    }
}

BlujayNewTabTip::BlujayNewTabTip(QWidget* parent)
    : QWidget(parent)
    , m_text(tr("for new tab (or click here)"))
{
    setObjectName(QStringLiteral("BlujayNewTabTip"));
    setFocusPolicy(Qt::NoFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_TranslucentBackground, true);
    hide();
}

void BlujayNewTabTip::set_colors(BlujayOverlayColors const& colors)
{
    m_colors = colors;
    update();
}

void BlujayNewTabTip::set_key(QString key)
{
    if (key.isEmpty() || m_key == key)
        return;
    m_key = AK::move(key);
    update();
}

QSize BlujayNewTabTip::card_size_hint() const
{
    QFont key_font = font();
    key_font.setPixelSize(13);
    key_font.setWeight(QFont::Bold);
    QFontMetrics key_metrics(key_font);

    QFont text_font = font();
    text_font.setPixelSize(13);
    text_font.setWeight(QFont::DemiBold);
    QFontMetrics text_metrics(text_font);

    int key_width = max(26, static_cast<int>(std::ceil(blujay_measure_vector_symbol_text(m_key, key_font, key_metrics))) + 12);
    int text_width = text_metrics.horizontalAdvance(m_text);
    int total_width = HORIZONTAL_PADDING * 2 + key_width + KEYCAP_GAP + text_width + 4;
    return { total_width, CARD_HEIGHT };
}

QSize BlujayNewTabTip::sizeHint() const
{
    auto card = card_size_hint();
    return { card.width() + PAINT_MARGIN * 2, card.height() + PAINT_MARGIN * 2 };
}

// Fills in a line as a pen would ink it, with a width that changes along the way.
template<typename HalfWidth>
static QPainterPath ink_stroke(QPainterPath const& line, HalfWidth half_width)
{
    static constexpr int STEPS = 48;
    QPolygonF outline;
    QPolygonF other_side;
    for (int i = 0; i <= STEPS; ++i) {
        qreal t = static_cast<qreal>(i) / STEPS;
        auto normal = QLineF::fromPolar(half_width(t), line.angleAtPercent(t) + 90.0).p2();
        outline.append(line.pointAtPercent(t) + normal);
        other_side.prepend(line.pointAtPercent(t) - normal);
    }
    outline += other_side;

    QPainterPath ink;
    ink.addPolygon(outline);
    ink.closeSubpath();
    for (qreal end : { 0.0, 1.0 }) {
        QPainterPath cap;
        cap.addEllipse(line.pointAtPercent(end), half_width(end), half_width(end));
        ink = ink.united(cap);
    }
    return ink;
}

// A curved arrow in one confident stroke: it starts light, swells through the bend, and ends in two flicks of the pen.
static QPainterPath ink_arrow(QPointF start, QPointF control1, QPointF control2, QPointF tip)
{
    QPainterPath shaft(start);
    shaft.cubicTo(control1, control2, tip);
    auto arrow = ink_stroke(shaft, [](qreal t) { return 0.8 + 1.6 * std::sin(t * 2.7); });

    // The head follows where the last stretch of the curve is going, as its exact direction at the tip looks twisted.
    auto near_tip = shaft.pointAtPercent(shaft.percentAtLength(shaft.length() - 14.0));
    auto backwards = QLineF(tip, near_tip).angle();
    struct Flick {
        qreal angle;
        qreal length;
    };
    for (auto [angle, length] : { Flick { 40.0, 25.0 }, Flick { -40.0, 22.0 } }) {
        // Each flick leaves the tip close to the shaft and opens outwards.
        QPainterPath flick(tip);
        flick.quadTo(tip + QLineF::fromPolar(length * 0.5, backwards + angle * 0.78).p2(), tip + QLineF::fromPolar(length, backwards + angle).p2());
        arrow = arrow.united(ink_stroke(flick, [](qreal t) { return 2.1 - 0.9 * t; }));
    }
    return arrow;
}

BlujayNewTabTip::Placement BlujayNewTabTip::compute_placement(QRect const& anchor_rect, QSize const& container_size, QSize const& card_size)
{
    static constexpr int EDGE_MARGIN = 16;
    // Far enough down to clear the first Shelf rows, and far enough left for the arrow to bend.
    static constexpr int CARD_DROP = 160;
    static constexpr int CARD_OFFSET = 92;

    int card_x = max(EDGE_MARGIN, anchor_rect.center().x() - CARD_OFFSET - card_size.width());
    int card_y = clamp(anchor_rect.bottom() + CARD_DROP, EDGE_MARGIN, max(EDGE_MARGIN, container_size.height() - card_size.height() - EDGE_MARGIN));
    QRectF card(card_x, card_y, card_size.width(), card_size.height());

    // The arrow comes up on the outer side of the button, clear of the Shelf's "+ Folder" below it.
    QPointF tip(anchor_rect.center().x() + 6.0, anchor_rect.bottom() + 8.0);
    qreal rise = max(40.0, card.center().y() - tip.y());
    qreal bend_x = min(tip.x() + 38.0, container_size.width() - 10.0);
    QPointF control2(bend_x, tip.y() + rise * 0.42);

    QPointF start(card.right() + 9.0, card.center().y());
    QPointF control1(tip.x() + 4.0, card.center().y() + 10.0);
    if (tip.x() - card.right() < 48.0) {
        // In a narrow window the card is right below the button, so the arrow leaves from its top instead.
        start = QPointF(min(card.right() - 28.0, tip.x() - 34.0), card.top() - 9.0);
        control1 = QPointF(start.x() + 8.0, start.y() - rise * 0.3);
    }
    auto arrow = ink_arrow(start, control1, control2, tip);

    auto widget_rect = card.united(arrow.boundingRect()).toAlignedRect().marginsAdded(QMargins(PAINT_MARGIN, PAINT_MARGIN, PAINT_MARGIN, PAINT_MARGIN));
    widget_rect &= QRect(QPoint(0, 0), container_size);

    QPointF origin = widget_rect.topLeft();
    return { widget_rect, card.translated(-origin).toRect(), tip - origin, arrow.translated(-origin) };
}

void BlujayNewTabTip::position_below(QRect const& anchor_rect, QSize const& container_size)
{
    auto placement = compute_placement(anchor_rect, container_size, card_size_hint());
    m_card_rect = placement.card_rect;
    m_arrow = placement.arrow;
    setGeometry(placement.widget_rect);

    // Only what is drawn takes clicks, so that the button the arrow points at, and what lies in its bend, still work.
    QPainterPathStroker around_arrow(QPen(Qt::black, 8.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    auto arrow_area = m_arrow.united(around_arrow.createStroke(m_arrow));
    setMask(QRegion(arrow_area.toFillPolygon().toPolygon(), Qt::WindingFill) + m_card_rect.adjusted(-4, -4, 4, 8));
    update();
}

void BlujayNewTabTip::mouseMoveEvent(QMouseEvent* event)
{
    setCursor(m_card_rect.contains(event->pos()) ? Qt::PointingHandCursor : Qt::ArrowCursor);
    QWidget::mouseMoveEvent(event);
}

void BlujayNewTabTip::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && m_card_rect.contains(event->pos()) && on_clicked) {
        event->accept();
        on_clicked();
        return;
    }
    event->ignore();
}

void BlujayNewTabTip::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    auto fill = m_colors.selection.isValid() ? m_colors.selection : palette().color(QPalette::Highlight);
    auto text_color = m_colors.selection_text.isValid() ? m_colors.selection_text : palette().color(QPalette::HighlightedText);
    auto accent = m_colors.accent.isValid() ? m_colors.accent : fill;
    auto border = m_colors.selection_border.isValid()
        ? m_colors.selection_border
        : blujay_with_alpha(text_color, 0.34);

    QRectF card = m_card_rect.isValid()
        ? QRectF(m_card_rect)
        : QRectF(PAINT_MARGIN, PAINT_MARGIN, width() - PAINT_MARGIN * 2, height() - PAINT_MARGIN * 2);

    // 1. The arrow, over a faint shadow that keeps it readable on any blurred page.
    painter.setPen(Qt::NoPen);
    painter.setBrush(m_colors.is_dark ? QColor(0, 0, 0, 90) : QColor(15, 23, 42, 30));
    painter.drawPath(m_arrow.translated(0.0, 1.6));
    painter.setBrush(m_colors.is_dark ? accent : accent.darker(112));
    painter.drawPath(m_arrow);

    // 2. Soft layered drop shadow beneath the floating hint card.
    QColor card_shadow = m_colors.is_dark ? QColor(0, 0, 0, 88) : QColor(15, 23, 42, 34);
    painter.setPen(Qt::NoPen);
    painter.setBrush(card_shadow);
    painter.drawRoundedRect(card.adjusted(-1.0, 3.0, 1.0, 5.0), CORNER_RADIUS + 1.0, CORNER_RADIUS + 1.0);

    // 3. Hint card surface & border.
    painter.setBrush(fill);
    painter.setPen(QPen(border, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawRoundedRect(card, CORNER_RADIUS, CORNER_RADIUS);

    // 4. Keycap [T] + label text.
    QFont key_font = font();
    key_font.setPixelSize(13);
    key_font.setWeight(QFont::Bold);
    QFontMetrics key_metrics(key_font);

    QFont text_font = font();
    text_font.setPixelSize(13);
    text_font.setWeight(QFont::DemiBold);

    int const key_width = max(26, static_cast<int>(std::ceil(blujay_measure_vector_symbol_text(m_key, key_font, key_metrics))) + 12);
    qreal const body_cy = card.center().y();
    qreal const key_x = card.left() + HORIZONTAL_PADDING;
    QRectF cap_rect(key_x, body_cy - KEYCAP_HEIGHT / 2.0, key_width, KEYCAP_HEIGHT);

    painter.setBrush(blujay_with_alpha(text_color, 0.17));
    painter.setPen(QPen(blujay_with_alpha(text_color, 0.38), 1.1));
    painter.drawRoundedRect(cap_rect, 6.0, 6.0);

    blujay_draw_vector_symbol_text(painter, cap_rect, Qt::AlignCenter, m_key, key_font, key_metrics, text_color);

    painter.setFont(text_font);
    painter.setPen(text_color);
    QRectF text_rect(cap_rect.right() + KEYCAP_GAP, card.top(), card.right() - (cap_rect.right() + KEYCAP_GAP) - HORIZONTAL_PADDING + 4.0, card.height());
    painter.drawText(text_rect, Qt::AlignVCenter | Qt::AlignLeft, m_text);
}

PaneHeaderWidget::PaneHeaderWidget(QString title, int left_inset, QWidget* parent)
    : QWidget(parent)
    , m_title(title)
    , m_left_inset(left_inset)
{
    setFixedHeight(40);
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
}

void PaneHeaderWidget::set_active(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    update();
}

void PaneHeaderWidget::set_scope_path(Vector<ScopeCrumb> path)
{
    bool same = path.size() == m_scope_path.size();
    if (same) {
        for (size_t i = 0; i < path.size(); ++i) {
            if (path[i].folder_id != m_scope_path[i].folder_id || path[i].title != m_scope_path[i].title) {
                same = false;
                break;
            }
        }
    }
    if (same)
        return;
    m_scope_path = AK::move(path);
    m_hovered_ancestor_index = -1;
    update();
}

void PaneHeaderWidget::set_scope_mode(BlujayTabTree::FolderMode mode)
{
    if (m_scope_mode == mode)
        return;
    m_scope_mode = mode;
    update();
}

void PaneHeaderWidget::set_editing_scope(bool editing)
{
    if (m_editing_scope == editing)
        return;
    m_editing_scope = editing;
    update();
}

void PaneHeaderWidget::set_action(QString const& label, QString const& tooltip)
{
    if (m_action_label == label && m_action_tooltip == tooltip)
        return;
    m_action_label = label;
    m_action_tooltip = tooltip;
    if (m_action_label.isEmpty() && m_hovered_region == HitRegion::Action) {
        m_hovered_region = HitRegion::None;
        setToolTip({});
    }
    update();
}

void PaneHeaderWidget::set_collapse_toggle(bool enabled, bool is_collapsed)
{
    if (m_has_collapse_toggle == enabled && m_is_collapsed == is_collapsed)
        return;
    m_has_collapse_toggle = enabled;
    m_is_collapsed = is_collapsed;
    m_compact_progress = (m_has_collapse_toggle && m_is_collapsed) ? 1.0 : 0.0;
    if (!m_has_collapse_toggle && m_hovered_region == HitRegion::Collapse) {
        m_hovered_region = HitRegion::None;
        setToolTip({});
    } else if (m_hovered_region == HitRegion::Collapse) {
        update_tooltip_for(HitRegion::Collapse, -1);
    }
    update();
}

void PaneHeaderWidget::set_compact_progress(qreal progress)
{
    qreal clamped = clamp(progress, 0.0, 1.0);
    if (std::abs(m_compact_progress - clamped) < 0.0001)
        return;
    m_compact_progress = clamped;
    update();
}

void PaneHeaderWidget::set_colors(BlujayOverlayColors const& colors)
{
    m_colors = colors;
    update();
}

QPixmap PaneHeaderWidget::capture_title_snapshot() const
{
    if (width() <= 0 || height() <= 0)
        return {};
    auto dpr = devicePixelRatioF();
    QPixmap pixmap(QSize(qRound(width() * dpr), qRound(height() * dpr)));
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    auto layout = compute_layout();
    qreal accent_left = 0;
    qreal accent_right = 0;
    paint_title_and_crumbs(painter, layout, accent_left, accent_right);
    if (m_active && accent_right > accent_left) {
        qreal line_y = height() - 1.5;
        qreal line_right = width() - 4.0;
        painter.setPen(QPen(m_colors.accent, 2.0, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(accent_left, line_y), QPointF(min(line_right, accent_right), line_y));
    }
    return pixmap;
}

void PaneHeaderWidget::animate_title_transition(int direction, QPixmap outgoing)
{
    stop_animations();
    if (direction == 0 || outgoing.isNull() || !isVisible())
        return;

    m_outgoing_title = AK::move(outgoing);
    m_title_anim_direction = direction > 0 ? 1 : -1;
    m_title_anim_progress = 0.0;

    if (!m_title_animation) {
        m_title_animation = new QVariantAnimation(this);
        m_title_animation->setStartValue(0.0);
        m_title_animation->setEndValue(1.0);
        m_title_animation->setEasingCurve(Motion::enter_easing());
        connect(m_title_animation, &QVariantAnimation::valueChanged, this, [this](QVariant const& value) {
            m_title_anim_progress = value.toReal();
            update();
        });
        connect(m_title_animation, &QVariantAnimation::finished, this, [this] {
            m_outgoing_title = {};
            m_title_anim_direction = 0;
            m_title_anim_progress = 1.0;
            update();
        });
    }
    m_title_animation->setDuration(SCOPE_STEP_DURATION_MS);
    m_title_animation->start();
    update();
}

void PaneHeaderWidget::stop_animations()
{
    if (m_title_animation && m_title_animation->state() == QAbstractAnimation::Running)
        m_title_animation->stop();
    bool had_outgoing = !m_outgoing_title.isNull() || m_title_anim_direction != 0;
    m_outgoing_title = {};
    m_title_anim_direction = 0;
    m_title_anim_progress = 1.0;
    if (had_outgoing)
        update();
}

void PaneHeaderWidget::resizeEvent(QResizeEvent* event)
{
    stop_animations();
    QWidget::resizeEvent(event);
}

QRect PaneHeaderWidget::scope_edit_rect() const
{
    auto layout = compute_layout();
    if (!layout.scope_rect.isValid())
        return {};
    int left = layout.scope_text_left - 4;
    int right = layout.action_rect.isValid() ? layout.action_rect.left() - 10 : width() - 6;
    int w = max(160, right - left);
    return QRect(left, 4, w, height() - 10);
}

void PaneHeaderWidget::mouseMoveEvent(QMouseEvent* event)
{
    int ancestor_index = -1;
    auto region = hit_test(event->pos(), ancestor_index);
    if (region != m_hovered_region || ancestor_index != m_hovered_ancestor_index) {
        m_hovered_region = region;
        m_hovered_ancestor_index = ancestor_index;
        update_tooltip_for(region, ancestor_index);
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void PaneHeaderWidget::leaveEvent(QEvent* event)
{
    if (m_hovered_region != HitRegion::None || m_hovered_ancestor_index >= 0) {
        m_hovered_region = HitRegion::None;
        m_hovered_ancestor_index = -1;
        setToolTip({});
        update();
    }
    QWidget::leaveEvent(event);
}

void PaneHeaderWidget::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        int ancestor_index = -1;
        switch (hit_test(event->pos(), ancestor_index)) {
        case HitRegion::Action:
            if (on_action_clicked) {
                on_action_clicked();
                event->accept();
                return;
            }
            break;
        case HitRegion::Collapse:
            if (on_collapse_clicked) {
                on_collapse_clicked();
                event->accept();
                return;
            }
            break;
        case HitRegion::Back:
            if (on_back_clicked) {
                on_back_clicked();
                event->accept();
                return;
            }
            break;
        case HitRegion::Ancestor: {
            auto layout = compute_layout();
            if (ancestor_index >= 0 && static_cast<size_t>(ancestor_index) < layout.ancestors.size() && on_ancestor_clicked) {
                on_ancestor_clicked(layout.ancestors[ancestor_index].folder_id);
                event->accept();
                return;
            }
            break;
        }
        case HitRegion::Scope:
            if (on_scope_clicked) {
                on_scope_clicked();
                event->accept();
                return;
            }
            break;
        case HitRegion::Header:
        case HitRegion::None:
            if (on_clicked) {
                on_clicked();
                event->accept();
                return;
            }
            break;
        }
    }
    QWidget::mousePressEvent(event);
}

void PaneHeaderWidget::contextMenuEvent(QContextMenuEvent* event)
{
    if (on_context_menu) {
        on_context_menu(event->globalPos());
        event->accept();
        return;
    }
    QWidget::contextMenuEvent(event);
}

void PaneHeaderWidget::paint_title_and_crumbs(QPainter& painter, Layout const& layout, qreal& out_accent_left, qreal& out_accent_right) const
{
    auto hover_fill = m_colors.hover;
    hover_fill.setAlphaF(hover_fill.alphaF() * (m_colors.is_dark ? 0.78 : 0.88));

    auto title_font = make_title_font();
    auto upper = m_title.toUpper();

    out_accent_left = m_left_inset;
    out_accent_right = m_left_inset;

    auto draw_separator = [&](int sep_x) {
        QPointF sep(sep_x, layout.band.center().y() + 0.5);
        painter.setPen(QPen(blujay_with_alpha(m_colors.guide, 0.72), 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawLine(QPointF(sep.x() - 1.8, sep.y() - 3.2), QPointF(sep.x() + 1.8, sep.y()));
        painter.drawLine(QPointF(sep.x() + 1.8, sep.y()), QPointF(sep.x() - 1.8, sep.y() + 3.2));
    };

    if (m_has_collapse_toggle && m_compact_progress >= 0.999) {
        // Compact Shelf header: show only the crisp expand button centered over the icon column.
        out_accent_left = 0;
        out_accent_right = 0;
    } else if (m_scope_path.is_empty()) {
        auto title_color = m_active
            ? m_colors.accent
            : (m_hovered_region == HitRegion::Header ? blujay_with_alpha(m_colors.text, 0.86) : m_colors.muted_text);
        painter.setFont(title_font);
        painter.setPen(title_color);
        painter.drawText(layout.title_rect, Qt::AlignVCenter | Qt::AlignLeft, upper);
        out_accent_left = layout.title_rect.left();
        out_accent_right = layout.title_rect.right();
    } else {
        // Back breadcrumb: ‹ DESK
        bool back_hovered = m_hovered_region == HitRegion::Back;
        if (back_hovered) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(hover_fill);
            painter.drawRoundedRect(layout.back_rect, 6.0, 6.0);
        }
        auto back_color = back_hovered ? m_colors.text : m_colors.muted_text;
        QPointF back_chev(layout.back_rect.left() + 8.0, layout.back_rect.center().y() + 0.5);
        painter.setPen(QPen(back_color, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawLine(QPointF(back_chev.x() + 2.2, back_chev.y() - 3.6), QPointF(back_chev.x() - 1.8, back_chev.y()));
        painter.drawLine(QPointF(back_chev.x() - 1.8, back_chev.y()), QPointF(back_chev.x() + 2.2, back_chev.y() + 3.6));

        painter.setFont(title_font);
        painter.setPen(back_color);
        painter.drawText(layout.back_rect.adjusted(15, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft, upper);

        for (int sep_x : layout.separator_xs)
            draw_separator(sep_x);

        // Ancestor folder crumbs (for nested Desk folders).
        auto ancestor_font = make_ancestor_font();
        QFontMetrics am(ancestor_font);
        for (size_t i = 0; i < layout.ancestors.size(); ++i) {
            auto const& crumb = layout.ancestors[i];
            bool crumb_hovered = m_hovered_region == HitRegion::Ancestor && m_hovered_ancestor_index == static_cast<int>(i);
            if (crumb_hovered) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(hover_fill);
                painter.drawRoundedRect(crumb.rect, 6.0, 6.0);
            }
            painter.setFont(ancestor_font);
            painter.setPen(crumb_hovered ? m_colors.text : m_colors.muted_text);
            auto text_rect = crumb.rect.adjusted(6, 0, -6, 0);
            auto elided = am.elidedText(crumb.label, Qt::ElideRight, max(0, text_rect.width()));
            painter.drawText(text_rect, Qt::AlignVCenter | Qt::AlignLeft, elided);
        }

        // Scoped folder pill (click to rename in place).
        if (layout.scope_rect.isValid()) {
            bool scope_hovered = m_hovered_region == HitRegion::Scope && !m_editing_scope;
            if (scope_hovered) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(hover_fill);
                painter.drawRoundedRect(layout.scope_rect, 6.0, 6.0);
            }

            // Crisp vector folder glyph sized to match the stepped-in header text.
            auto folder_color = m_active ? session_mode_accent(m_colors, m_scope_mode) : m_colors.muted_text;
            QRectF folder_rect(layout.scope_rect.left() + 6.0, layout.scope_rect.center().y() - 5.5, 14.5, 11.0);
            draw_folder_icon(painter, folder_rect, true, folder_color, 1.35, 0.16, false);

            if (!m_editing_scope) {
                auto scope_font = make_scope_font();
                QFontMetrics sm(scope_font);
                int text_right = layout.scope_rect.right() - (scope_hovered ? 24 : 6);
                auto elided = sm.elidedText(m_scope_path.last().title, Qt::ElideRight, max(0, text_right - layout.scope_text_left));
                painter.setFont(scope_font);
                painter.setPen(m_active ? m_colors.text : m_colors.muted_text);
                painter.drawText(QRect(layout.scope_text_left, layout.scope_rect.top(), max(0, text_right - layout.scope_text_left), layout.scope_rect.height()), Qt::AlignVCenter | Qt::AlignLeft, elided);

                if (scope_hovered) {
                    // Crisp vector edit pencil revealed on hover.
                    qreal px = layout.scope_rect.right() - 12.0;
                    qreal py = layout.scope_rect.center().y() + 0.5;
                    QPainterPath pencil;
                    pencil.moveTo(px - 4.5, py + 4.5);
                    pencil.lineTo(px - 3.7, py + 1.5);
                    pencil.lineTo(px + 1.8, py - 4.0);
                    pencil.lineTo(px + 4.0, py - 1.8);
                    pencil.lineTo(px - 1.5, py + 3.7);
                    pencil.closeSubpath();

                    painter.setPen(QPen(m_colors.muted_text, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                    painter.setBrush(blujay_with_alpha(m_colors.muted_text, 0.12));
                    painter.drawPath(pencil);
                    painter.setBrush(Qt::NoBrush);
                    painter.drawLine(QPointF(px + 0.3, py - 2.5), QPointF(px + 2.5, py - 0.3));
                }
            }

            out_accent_left = layout.scope_rect.left() + 4.0;
            out_accent_right = layout.scope_rect.right() - 4.0;
        }

        if (m_scope_mode != BlujayTabTree::FolderMode::Default && !m_editing_scope && layout.mode_pill_rect.isValid()) {
            auto pill_font = make_pill_font();
            QRectF pill_rect(layout.mode_pill_rect);
            bool is_private = m_scope_mode == BlujayTabTree::FolderMode::Private;
            QColor pill_accent = session_mode_accent(m_colors, m_scope_mode);
            painter.setPen(QPen(blujay_with_alpha(pill_accent, 0.50), 1.0));
            painter.setBrush(blujay_with_alpha(pill_accent, m_colors.is_dark ? 0.22 : 0.14));
            painter.drawRoundedRect(pill_rect, 9.5, 9.5);
            painter.setFont(pill_font);
            painter.setPen(pill_accent);
            painter.drawText(pill_rect, Qt::AlignCenter, is_private ? tr("Private") : tr("Isolated"));
        }
    }
}

void PaneHeaderWidget::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    auto layout = compute_layout();
    auto hover_fill = m_colors.hover;
    hover_fill.setAlphaF(hover_fill.alphaF() * (m_colors.is_dark ? 0.78 : 0.88));

    qreal const expand_alpha = m_has_collapse_toggle
        ? clamp((1.0 - m_compact_progress - 0.15) / 0.85, 0.0, 1.0)
        : 1.0;

    qreal const line_y = height() - 1.5;
    qreal const line_right = width() - 4.0;

    // Unified full-width baseline hairline spanning the exact column pill width.
    qreal hairline_alpha = (!m_active && m_hovered_region == HitRegion::Header) ? 0.42 : 0.24;
    painter.setPen(QPen(blujay_with_alpha(m_colors.guide, hairline_alpha), 1.0));
    painter.drawLine(QPointF(m_left_inset, line_y), QPointF(line_right, line_y));

    bool const is_animating_title = m_title_anim_direction != 0 && !m_outgoing_title.isNull() && m_title_anim_progress < 1.0;
    if (is_animating_title) {
        int clip_left = max(0, m_left_inset - 6);
        int clip_right = layout.action_rect.isValid()
            ? layout.action_rect.left() - 6
            : (layout.collapse_rect.isValid() ? layout.collapse_rect.left() - 4 : width() - 4);
        if (clip_right > clip_left) {
            painter.save();
            painter.setClipRect(QRect(clip_left, 0, clip_right - clip_left, height()));

            qreal t = m_title_anim_progress;
            qreal out_opacity = max(0.0, 1.0 - t * 1.45);
            if (out_opacity > 0.001) {
                painter.save();
                painter.setOpacity(out_opacity);
                painter.drawPixmap(QPointF(-m_title_anim_direction * SCOPE_HEADER_SLIDE_PX * t, 0.0), m_outgoing_title);
                painter.restore();
            }

            painter.save();
            painter.setOpacity(t);
            painter.translate(m_title_anim_direction * SCOPE_HEADER_SLIDE_PX * (1.0 - t), 0.0);
            qreal accent_left = 0;
            qreal accent_right = 0;
            paint_title_and_crumbs(painter, layout, accent_left, accent_right);
            if (m_active && accent_right > accent_left) {
                painter.setPen(QPen(m_colors.accent, 2.0, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(QPointF(accent_left, line_y), QPointF(min(line_right, accent_right), line_y));
            }
            painter.restore();

            painter.restore();
        }
    } else if (expand_alpha > 0.01) {
        painter.save();
        if (m_has_collapse_toggle && layout.collapse_rect.isValid() && m_compact_progress > 0.001) {
            painter.setClipRect(QRect(0, 0, max(0, layout.collapse_rect.left() - 4), height()));
            painter.setOpacity(expand_alpha);
        }
        qreal accent_bar_left = m_left_inset;
        qreal accent_bar_right = m_left_inset;
        paint_title_and_crumbs(painter, layout, accent_bar_left, accent_bar_right);

        // Crisp 2px rounded accent indicator bar anchored cleanly beneath the active pane's title or scoped folder.
        if (m_active && accent_bar_right > accent_bar_left) {
            painter.setPen(QPen(m_colors.accent, 2.0, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(accent_bar_left, line_y), QPointF(min(line_right, accent_bar_right), line_y));
        }
        painter.restore();
    }

    // Right-aligned quiet ghost action (+ Folder) integrated above the full-width baseline.
    if (layout.action_rect.isValid() && expand_alpha > 0.01) {
        painter.save();
        if (m_has_collapse_toggle && m_compact_progress > 0.001) {
            painter.setClipRect(QRect(0, 0, max(0, layout.collapse_rect.left() - 4), height()));
            painter.setOpacity(expand_alpha);
        }
        bool action_hovered = m_hovered_region == HitRegion::Action;
        if (action_hovered) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(hover_fill);
            painter.drawRoundedRect(layout.action_rect, 6.5, 6.5);
        }

        auto plus_color = action_hovered
            ? m_colors.accent
            : (m_active ? blujay_with_alpha(m_colors.accent, 0.82) : blujay_with_alpha(m_colors.muted_text, 0.72));
        QPointF plus_center(layout.action_rect.left() + 11.5, layout.action_rect.center().y() + 0.5);
        painter.setPen(QPen(plus_color, 1.45, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(plus_center.x() - 3.5, plus_center.y()), QPointF(plus_center.x() + 3.5, plus_center.y()));
        painter.drawLine(QPointF(plus_center.x(), plus_center.y() - 3.5), QPointF(plus_center.x(), plus_center.y() + 3.5));

        auto action_font = make_action_font();
        painter.setFont(action_font);
        painter.setPen(action_hovered ? m_colors.text : blujay_with_alpha(m_colors.muted_text, m_active ? 0.90 : 0.75));
        painter.drawText(layout.action_rect.adjusted(20, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft, m_action_label);
        painter.restore();
    }

    // Optional collapse/expand double-chevron button (used on the Shelf header).
    if (layout.collapse_rect.isValid()) {
        bool collapse_hovered = m_hovered_region == HitRegion::Collapse;
        if (collapse_hovered) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(hover_fill);
            painter.drawRoundedRect(layout.collapse_rect, 6.5, 6.5);
        }
        auto chev_color = collapse_hovered
            ? m_colors.text
            : (m_active ? blujay_with_alpha(m_colors.accent, 0.88) : blujay_with_alpha(m_colors.muted_text, 0.82));
        painter.setPen(QPen(chev_color, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        qreal cx = layout.collapse_rect.center().x();
        qreal cy = layout.collapse_rect.center().y() + 0.5;
        qreal dir = 1.0 - 2.0 * m_compact_progress; // morphs smoothly between » (+1) and « (-1)
        for (qreal offset : { -2.6, 2.2 }) {
            qreal tip_x = cx + offset + dir * 2.0;
            qreal base_x = cx + offset - dir * 2.0;
            painter.drawLine(QPointF(base_x, cy - 3.6), QPointF(tip_x, cy));
            painter.drawLine(QPointF(tip_x, cy), QPointF(base_x, cy + 3.6));
        }
    }
}

QFont PaneHeaderWidget::make_title_font() const
{
    QFont f = font();
    f.setPixelSize(11);
    f.setWeight(QFont::Bold);
    f.setLetterSpacing(QFont::AbsoluteSpacing, 1.35);
    return f;
}

QFont PaneHeaderWidget::make_ancestor_font() const
{
    QFont f = font();
    f.setPixelSize(12);
    f.setWeight(QFont::Medium);
    return f;
}

QFont PaneHeaderWidget::make_scope_font() const
{
    QFont f = font();
    f.setPixelSize(16);
    f.setWeight(QFont::DemiBold);
    return f;
}

QFont PaneHeaderWidget::make_action_font() const
{
    QFont f = font();
    f.setPixelSize(11);
    f.setWeight(QFont::DemiBold);
    return f;
}

QFont PaneHeaderWidget::make_pill_font() const
{
    QFont f = font();
    f.setPixelSize(10);
    f.setWeight(QFont::DemiBold);
    return f;
}

PaneHeaderWidget::Layout PaneHeaderWidget::compute_layout() const
{
    Layout l;
    l.band = rect().adjusted(m_left_inset, 2, -4, -4);
    int cy = l.band.center().y();

    int right_limit = l.band.right();
    if (m_has_collapse_toggle && m_compact_progress >= 0.999) {
        int btn_w = 26;
        int btn_h = 24;
        int btn_x = l.band.left() + max(0, (l.band.width() - btn_w) / 2);
        l.collapse_rect = QRect(btn_x, cy - btn_h / 2, btn_w, btn_h);
        return l;
    }

    if (m_has_collapse_toggle) {
        int expanded_w = 24;
        int compact_w = 26;
        int btn_h = 24;
        int expanded_x = l.band.right() - expanded_w;
        int compact_x = l.band.left() + max(0, (l.band.width() - compact_w) / 2);
        qreal const btn_compact = clamp((m_compact_progress - 0.85) / 0.15, 0.0, 1.0);
        int btn_w = qRound(expanded_w + (compact_w - expanded_w) * btn_compact);
        int btn_x = qRound(expanded_x + (compact_x - expanded_x) * btn_compact);
        l.collapse_rect = QRect(btn_x, cy - btn_h / 2, btn_w, btn_h);
        right_limit = l.collapse_rect.left() - 4;
    }

    if (!m_action_label.isEmpty()) {
        QFontMetrics am(make_action_font());
        int action_w = 20 + am.horizontalAdvance(m_action_label) + 9;
        int action_h = 24;
        l.action_rect = QRect(right_limit - action_w, cy - action_h / 2, action_w, action_h);
        right_limit = l.action_rect.left() - 8;
    }

    QFontMetrics tm(make_title_font());
    int title_w = tm.horizontalAdvance(m_title.toUpper());

    if (m_scope_path.is_empty()) {
        l.title_rect = QRect(l.band.left(), l.band.top(), min(title_w + 2, max(0, right_limit - l.band.left())), l.band.height());
    } else {
        int back_h = 24;
        int back_w = 15 + title_w + 7;
        l.back_rect = QRect(l.band.left() - 4, cy - back_h / 2, back_w, back_h);

        int pill_w = 0;
        int pill_gap = 0;
        if (m_scope_mode != BlujayTabTree::FolderMode::Default && !m_editing_scope) {
            QFontMetrics pm(make_pill_font());
            auto label = m_scope_mode == BlujayTabTree::FolderMode::Private ? tr("Private") : tr("Isolated");
            pill_w = pm.horizontalAdvance(label) + 14;
            pill_gap = 6;
        }

        int cursor_x = l.back_rect.right();
        constexpr int sep_span = 14;
        constexpr int min_leaf_w = 96;
        constexpr int max_ancestor_w = 108;

        size_t ancestor_count = m_scope_path.size() > 1 ? m_scope_path.size() - 1 : 0;
        if (ancestor_count > 0) {
            QFontMetrics anc_m(make_ancestor_font());
            int budget_for_ancestors = (right_limit - pill_w - pill_gap - min_leaf_w) - (cursor_x + sep_span);

            // Try fitting all ancestors; if too tight, collapse earlier ancestors into a clickable "…" + immediate parent.
            Vector<AncestorLayout> candidates;
            int total_w = 0;
            for (size_t i = 0; i < ancestor_count; ++i) {
                int w = min(max_ancestor_w, anc_m.horizontalAdvance(m_scope_path[i].title) + 12);
                candidates.append({
                    .folder_id = m_scope_path[i].folder_id,
                    .label = m_scope_path[i].title,
                    .tooltip = tr("Step out to “%1”").arg(m_scope_path[i].title),
                    .rect = QRect(0, 0, w, back_h),
                });
                total_w += w + sep_span;
            }

            if (total_w > budget_for_ancestors && ancestor_count > 1) {
                candidates.clear();
                int ellipsis_w = anc_m.horizontalAdvance(QStringLiteral("…")) + 12;
                auto const& immediate_parent = m_scope_path[ancestor_count - 1];
                auto const& earlier_ancestor = m_scope_path[ancestor_count - 2];
                int parent_w = min(max_ancestor_w, anc_m.horizontalAdvance(immediate_parent.title) + 12);
                if (ellipsis_w + sep_span + parent_w + sep_span <= budget_for_ancestors) {
                    candidates.append({
                        .folder_id = earlier_ancestor.folder_id,
                        .label = QStringLiteral("…"),
                        .tooltip = tr("Step out to “%1”").arg(earlier_ancestor.title),
                        .rect = QRect(0, 0, ellipsis_w, back_h),
                    });
                    candidates.append({
                        .folder_id = immediate_parent.folder_id,
                        .label = immediate_parent.title,
                        .tooltip = tr("Step out to “%1”").arg(immediate_parent.title),
                        .rect = QRect(0, 0, parent_w, back_h),
                    });
                } else if (parent_w + sep_span <= budget_for_ancestors) {
                    candidates.append({
                        .folder_id = immediate_parent.folder_id,
                        .label = immediate_parent.title,
                        .tooltip = tr("Step out to “%1”").arg(immediate_parent.title),
                        .rect = QRect(0, 0, parent_w, back_h),
                    });
                } else if (budget_for_ancestors > ellipsis_w + sep_span) {
                    candidates.append({
                        .folder_id = immediate_parent.folder_id,
                        .label = QStringLiteral("…"),
                        .tooltip = tr("Step out to “%1”").arg(immediate_parent.title),
                        .rect = QRect(0, 0, ellipsis_w, back_h),
                    });
                }
            } else if (total_w > budget_for_ancestors && ancestor_count == 1) {
                int avail = budget_for_ancestors - sep_span;
                if (avail >= 36)
                    candidates[0].rect.setWidth(min(candidates[0].rect.width(), avail));
                else
                    candidates.clear();
            }

            for (auto& crumb : candidates) {
                l.separator_xs.append(cursor_x + sep_span / 2);
                cursor_x += sep_span;
                crumb.rect = QRect(cursor_x, cy - back_h / 2, crumb.rect.width(), back_h);
                cursor_x = crumb.rect.right();
                l.ancestors.append(AK::move(crumb));
            }
        }

        l.separator_xs.append(cursor_x + sep_span / 2);
        int scope_left = cursor_x + sep_span;

        int max_scope_w = right_limit - scope_left - pill_w - pill_gap;
        if (max_scope_w > 32) {
            QFontMetrics sm(make_scope_font());
            int scope_h = min(28, max(back_h, l.band.height()));
            int natural_w = 26 + sm.horizontalAdvance(m_scope_path.last().title) + 26;
            int scope_w = min(natural_w, max_scope_w);
            l.scope_rect = QRect(scope_left, cy - scope_h / 2, scope_w, scope_h);
            l.scope_text_left = scope_left + 26;
            if (pill_w > 0) {
                int pill_h = 19;
                l.mode_pill_rect = QRect(l.scope_rect.right() + pill_gap, cy - pill_h / 2, pill_w, pill_h);
            }
        }
    }
    return l;
}

PaneHeaderWidget::HitRegion PaneHeaderWidget::hit_test(QPoint const& pos, int& out_ancestor_index) const
{
    out_ancestor_index = -1;
    auto layout = compute_layout();
    if (layout.collapse_rect.isValid() && layout.collapse_rect.contains(pos))
        return HitRegion::Collapse;
    if (layout.action_rect.isValid() && layout.action_rect.contains(pos))
        return HitRegion::Action;
    if (!m_scope_path.is_empty()) {
        if (layout.back_rect.isValid() && layout.back_rect.contains(pos))
            return HitRegion::Back;
        for (size_t i = 0; i < layout.ancestors.size(); ++i) {
            if (layout.ancestors[i].rect.contains(pos)) {
                out_ancestor_index = static_cast<int>(i);
                return HitRegion::Ancestor;
            }
        }
        if (layout.scope_rect.isValid() && layout.scope_rect.contains(pos))
            return HitRegion::Scope;
    }
    if (rect().contains(pos))
        return HitRegion::Header;
    return HitRegion::None;
}

void PaneHeaderWidget::update_tooltip_for(HitRegion region, int ancestor_index)
{
    switch (region) {
    case HitRegion::Action:
        setToolTip(m_action_tooltip);
        break;
    case HitRegion::Collapse:
        setToolTip(m_is_collapsed ? tr("Expand Shelf") : tr("Collapse Shelf"));
        break;
    case HitRegion::Back:
#if defined(AK_OS_MACOS)
        setToolTip(m_scope_path.size() > 1 ? tr("Back to all Desk tabs") : tr("Back to all Desk tabs (← or Backspace)"));
#else
        setToolTip(m_scope_path.size() > 1 ? tr("Back to all Desk tabs") : tr("Back to all Desk tabs (Left or Backspace)"));
#endif
        break;
    case HitRegion::Ancestor: {
        auto layout = compute_layout();
        if (ancestor_index >= 0 && static_cast<size_t>(ancestor_index) < layout.ancestors.size())
            setToolTip(layout.ancestors[ancestor_index].tooltip);
        break;
    }
    case HitRegion::Scope:
        setToolTip(tr("Click to rename this Desk folder"));
        break;
    case HitRegion::Header:
        setToolTip(m_active ? QString {} : tr("Switch to %1 (Tab)").arg(m_title));
        break;
    case HitRegion::None:
        setToolTip({});
        break;
    }
}

static void draw_fallback_row_icon(QPainter& painter, QRectF const& icon_rect, BlujayOverlayRowKind row_kind, bool is_collapsed, QColor const& color)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    auto c = icon_rect.center();

    if (row_kind == BlujayOverlayRowKind::Go) {
        // Right arrow for "Go to..."
        QPen pen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.drawLine(QPointF(c.x() - 5.0, c.y()), QPointF(c.x() + 4.5, c.y()));
        painter.drawLine(QPointF(c.x() + 0.5, c.y() - 4.0), QPointF(c.x() + 4.5, c.y()));
        painter.drawLine(QPointF(c.x() + 0.5, c.y() + 4.0), QPointF(c.x() + 4.5, c.y()));
    } else if (row_kind == BlujayOverlayRowKind::ShelfFolder || row_kind == BlujayOverlayRowKind::DeskFolder) {
        // Crisp vector folder icon (closed vs open).
        QRectF folder_rect(c.x() - 6.8, c.y() - 5.2, 13.6, 10.6);
        draw_folder_icon(painter, folder_rect, is_collapsed, color, 1.35, is_collapsed ? 0.24 : 0.12, true);
    } else if (row_kind == BlujayOverlayRowKind::Bookmark) {
        // Crisp 5-point star for saved Shelf items without a cached favicon.
        QPainterPath star;
        constexpr double outer_r = 6.0;
        constexpr double inner_r = 2.6;
        for (int i = 0; i < 10; ++i) {
            double angle = -M_PI / 2.0 + i * (M_PI / 5.0);
            double r = (i % 2 == 0) ? outer_r : inner_r;
            QPointF pt(c.x() + std::cos(angle) * r, c.y() + std::sin(angle) * r);
            if (i == 0)
                star.moveTo(pt);
            else
                star.lineTo(pt);
        }
        star.closeSubpath();
        painter.setPen(QPen(color, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(blujay_with_alpha(color, 0.18));
        painter.drawPath(star);
    } else if (row_kind == BlujayOverlayRowKind::History) {
        // Minimal clock for history items.
        QPen pen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(c, 5.6, 5.6);
        painter.drawLine(c, QPointF(c.x(), c.y() - 3.2));
        painter.drawLine(c, QPointF(c.x() + 2.5, c.y() + 1.3));
    } else if (row_kind == BlujayOverlayRowKind::SearchSuggestion) {
        // Minimal magnifying glass for search suggestions.
        QPen pen(color, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QPointF(c.x() - 1.2, c.y() - 1.2), 4.4, 4.4);
        painter.drawLine(QPointF(c.x() + 2.0, c.y() + 2.0), QPointF(c.x() + 5.4, c.y() + 5.4));
    } else {
        // Minimal globe for tabs without a favicon.
        QPen pen(color, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(c, 5.6, 5.6);
        painter.drawEllipse(c, 2.6, 5.6);
        painter.drawLine(QPointF(c.x() - 5.3, c.y()), QPointF(c.x() + 5.3, c.y()));
    }

    painter.restore();
}

static void draw_chevron(QPainter& painter, QPointF center, qreal openness, QColor const& color)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    QPen pen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.translate(center);
    painter.rotate(clamp(openness, 0.0, 1.0) * 90.0);
    // Right-pointing chevron ▸ at 0°, rotates smoothly to down-pointing ▾ at 90°.
    painter.drawLine(QPointF(-2.0, -3.6), QPointF(2.2, 0.0));
    painter.drawLine(QPointF(2.2, 0.0), QPointF(-2.0, 3.6));
    painter.restore();
}

int OverlayRowDelegate::compact_shelf_width_for_depth(int max_depth)
{
    int clamped_depth = clamp(max_depth, 0, MAX_VISUAL_TREE_DEPTH);
    // Left 1-9 keycap gutter (32) + tree indent (depth * TREE_INDENT_PX) + compact 40px icon pill + right margin & scrollbar breathing room (16).
    return LEFT_NUMBER_GUTTER_PX + clamped_depth * TREE_INDENT_PX + 40 + 16;
}

OverlayRowDelegate::OverlayRowDelegate(int left_gutter, QObject* parent)
    : QStyledItemDelegate(parent)
    , m_left_gutter(left_gutter)
{
}

bool OverlayRowDelegate::row_has_hover_close(QModelIndex const& index) const
{
    auto kind = static_cast<BlujayOverlayRowKind>(index.data(ROW_KIND_ROLE).toInt());
    return m_show_hover_close && kind == BlujayOverlayRowKind::OpenTab && index.row() != m_editing_row;
}

QRect OverlayRowDelegate::close_button_rect_for(QRect const& item_rect) const
{
    int pill_right = item_rect.right() - 4;
    constexpr int button_size = 22;
    int x = pill_right - 8 - button_size;
    int y = item_rect.top() + (item_rect.height() - button_size) / 2;
    return QRect(x, y, button_size, button_size);
}

bool OverlayRowDelegate::row_has_stop_sharing(QModelIndex const& index) const
{
    return index.data(ROW_SHARING_DISPLAY_ROLE).toBool() && index.row() != m_editing_row;
}

// Leaves room for the close button even while that is hidden, so that hovering the row does not move this one away.
QRect OverlayRowDelegate::stop_sharing_button_rect_for(QRect const& item_rect, QModelIndex const& index) const
{
    constexpr int button_width = 42;
    constexpr int button_height = 22;
    int right = row_has_hover_close(index) ? close_button_rect_for(item_rect).left() - 6 : item_rect.right() - 14;
    int y = item_rect.top() + (item_rect.height() - button_height) / 2;
    return QRect(right - button_width, y, button_width, button_height);
}

bool OverlayRowDelegate::row_has_chevron(QModelIndex const& index)
{
    auto row_kind = static_cast<BlujayOverlayRowKind>(index.data(ROW_KIND_ROLE).toInt());
    if (row_kind == BlujayOverlayRowKind::ShelfFolder || row_kind == BlujayOverlayRowKind::DeskFolder)
        return true;
    if (row_kind == BlujayOverlayRowKind::OpenTab && index.data(ROW_DESCENDANT_COUNT_ROLE).toInt() > 0)
        return true;
    return false;
}

QRect OverlayRowDelegate::chevron_rect_for(QRect const& item_rect, int depth) const
{
    int visual_depth = qMin(depth, MAX_VISUAL_TREE_DEPTH);
    int indent = visual_depth * TREE_INDENT_PX;
    int pill_left = item_rect.left() + m_left_gutter + indent;
    return QRect(pill_left + 4, item_rect.top(), CHEVRON_HIT_WIDTH_PX, item_rect.height());
}

QRect OverlayRowDelegate::title_rect_for(QRect const& item_rect, QModelIndex const& index) const
{
    int visual_depth = qMin(index.data(ROW_DEPTH_ROLE).toInt(), MAX_VISUAL_TREE_DEPTH);
    int indent = visual_depth * TREE_INDENT_PX;
    int pill_left = item_rect.left() + m_left_gutter + indent;
    int pill_right = item_rect.right() - 4;
    int text_left = pill_left + 10 + (row_has_chevron(index) ? 16 : 0) + 24 + 6;
    int top = item_rect.top() + 5;
    int height = max(24, item_rect.height() - 10);
    int width = max(80, pill_right - text_left - 6);
    return QRect(text_left, top, width, height);
}

QRect OverlayRowDelegate::address_edit_rect_for(QRect const& item_rect, QModelIndex const& index) const
{
    int visual_depth = qMin(index.data(ROW_DEPTH_ROLE).toInt(), MAX_VISUAL_TREE_DEPTH);
    int indent = visual_depth * TREE_INDENT_PX;
    int pill_left = item_rect.left() + m_left_gutter + indent;
    int pill_right = item_rect.right() - 4;
    int edit_left = pill_left + 10 + (row_has_chevron(index) ? 16 : 0) + 24 + 6;
    int edit_top = item_rect.top() + 40;
    int edit_height = 30;
    int edit_width = max(80, pill_right - edit_left - 10);
    return QRect(edit_left, edit_top, edit_width, edit_height);
}

QSize OverlayRowDelegate::sizeHint(QStyleOptionViewItem const&, QModelIndex const& index) const
{
    if (index.data(ROW_IS_HEADER_ROLE).toBool())
        return { 0, index.row() == 0 ? 28 : 34 };
    if (index.data(ROW_IS_EMPTY_STATE_ROLE).toBool())
        return { 0, 84 };
    if (index.row() == m_editing_row && m_editing_mode == EditingMode::Address)
        return { 0, 80 };
    return { 0, 42 };
}

bool blujay_icon_needs_contrast(QImage const& icon, QColor const& background)
{
    if (icon.isNull() || !background.isValid())
        return false;
    // A coarse sample is enough to tell, and keeps this cheap for large favicons.
    auto sample = icon.scaled(16, 16, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32);
    qreal total = 0;
    qreal visible = 0;
    for (int y = 0; y < sample.height(); ++y) {
        for (int x = 0; x < sample.width(); ++x) {
            auto pixel = QColor::fromRgba(sample.pixel(x, y));
            total += pixel.alphaF();
            pixel.setAlpha(255);
            if (blujay_contrast_ratio(pixel, background) >= 1.7)
                visible += qAlpha(sample.pixel(x, y)) / 255.0;
        }
    }
    // An icon with a small bright mark on a dark square, such as X's, is still easy to recognize.
    constexpr qreal MIN_VISIBLE_SHARE = 0.08;
    return total > 0 && visible / total < MIN_VISIBLE_SHARE;
}

bool OverlayRowDelegate::icon_needs_contrast(QIcon const& icon) const
{
    if (auto cached = m_icon_contrast_cache.constFind(icon.cacheKey()); cached != m_icon_contrast_cache.constEnd())
        return *cached;
    constexpr int MAX_CACHED_ICONS = 1024;
    if (m_icon_contrast_cache.size() >= MAX_CACHED_ICONS)
        m_icon_contrast_cache.clear();
    bool needs_contrast = blujay_icon_needs_contrast(icon.pixmap(QSize(24, 24)).toImage(), m_colors.backdrop);
    m_icon_contrast_cache.insert(icon.cacheKey(), needs_contrast);
    return needs_contrast;
}

void OverlayRowDelegate::draw_favicon_badge(QPainter& painter, QRectF const& badge_rect, qreal radius, QIcon const& icon, QColor badge_color, bool on_selection) const
{
    auto icon_rect = badge_rect;
    if (!on_selection && icon_needs_contrast(icon)) {
        badge_color = blujay_with_alpha(m_colors.text, 0.92);
        auto inset = badge_rect.width() / 8.0;
        icon_rect.adjust(inset, inset, -inset, -inset);
    }

    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(badge_color);
    painter.drawRoundedRect(badge_rect, radius, radius);

    auto dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
    auto pixmap = icon.pixmap(QSize(qRound(badge_rect.width()), qRound(badge_rect.height())), dpr, QIcon::Normal);
    if (!pixmap.isNull()) {
        QPainterPath clip;
        clip.addRoundedRect(badge_rect, radius, radius);
        painter.setClipPath(clip);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        auto fitted = QSizeF(pixmap.size()).scaled(icon_rect.size(), Qt::KeepAspectRatio);
        QRectF target(QPointF(icon_rect.center().x() - fitted.width() / 2.0, icon_rect.center().y() - fitted.height() / 2.0), fitted);
        painter.drawPixmap(target, pixmap, QRectF(pixmap.rect()));
    }
    painter.restore();
}

void OverlayRowDelegate::paint(QPainter* painter, QStyleOptionViewItem const& option, QModelIndex const& index) const
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);

    if (index.data(ROW_IS_HEADER_ROLE).toBool()) {
        paint_header(*painter, option, index);
        painter->restore();
        return;
    }
    if (index.data(ROW_IS_EMPTY_STATE_ROLE).toBool()) {
        paint_empty_state(*painter, option, index);
        painter->restore();
        return;
    }

    paint_item(*painter, option, index);
    painter->restore();
}

void OverlayRowDelegate::paint_header(QPainter& painter, QStyleOptionViewItem const& option, QModelIndex const& index) const
{
    auto title = index.data(Qt::DisplayRole).toString().toUpper();
    auto count = index.data(ROW_HEADER_COUNT_ROLE).toInt();

    QFont header_font = option.font;
    header_font.setPixelSize(10);
    header_font.setWeight(QFont::Bold);
    header_font.setLetterSpacing(QFont::AbsoluteSpacing, 1.1);
    QFontMetrics metrics(header_font);

    int top_pad = index.row() == 0 ? 4 : 10;
    QRect band = option.rect.adjusted(m_left_gutter + 4, top_pad, -8, -2);
    int text_w = metrics.horizontalAdvance(title);

    painter.setFont(header_font);
    painter.setPen(m_colors.muted_text);
    painter.drawText(QRect(band.left(), band.top(), text_w + 4, band.height()), Qt::AlignVCenter | Qt::AlignLeft, title);

    int rule_left = band.left() + text_w + 8;
    if (count > 0) {
        auto count_text = QString::number(count);
        QFont count_font = option.font;
        count_font.setPixelSize(10);
        count_font.setWeight(QFont::DemiBold);
        QFontMetrics count_metrics(count_font);
        int pill_w = max(18, count_metrics.horizontalAdvance(count_text) + 8);
        int pill_h = 15;
        QRectF pill_rect(rule_left, band.center().y() - pill_h / 2.0, pill_w, pill_h);

        painter.setPen(Qt::NoPen);
        painter.setBrush(blujay_with_alpha(m_colors.text, m_colors.is_dark ? 0.08 : 0.07));
        painter.drawRoundedRect(pill_rect, pill_h / 2.0, pill_h / 2.0);
        painter.setFont(count_font);
        painter.setPen(m_colors.muted_text);
        painter.drawText(pill_rect, Qt::AlignCenter, count_text);
        rule_left = static_cast<int>(pill_rect.right()) + 8;
    }

    if (rule_left < band.right()) {
        painter.setPen(QPen(blujay_with_alpha(m_colors.guide, 0.22), 1.0));
        qreal cy = band.center().y() + 0.5;
        painter.drawLine(QPointF(rule_left, cy), QPointF(band.right(), cy));
    }
}

void OverlayRowDelegate::paint_empty_state(QPainter& painter, QStyleOptionViewItem const& option, QModelIndex const& index) const
{
    if (m_compact_progress >= 0.95)
        return;
    painter.save();
    if (m_compact_progress > 0.001)
        painter.setOpacity(painter.opacity() * (1.0 - m_compact_progress));
    QFont font = option.font;
    font.setPixelSize(13);
    painter.setFont(font);
    painter.setPen(blujay_with_alpha(m_colors.muted_text, 0.85));
    painter.drawText(option.rect.adjusted(16, 0, -16, 0), Qt::AlignCenter | Qt::TextWordWrap, index.data(Qt::DisplayRole).toString());
    painter.restore();
}

void OverlayRowDelegate::paint_item(QPainter& painter, QStyleOptionViewItem const& option, QModelIndex const& index) const
{
    auto depth = index.data(ROW_DEPTH_ROLE).toInt();
    auto visual_depth = qMin(depth, MAX_VISUAL_TREE_DEPTH);
    auto indent = visual_depth * TREE_INDENT_PX;

    bool const raw_selected = (option.state & QStyle::State_Selected) != 0;
    bool const is_selected = raw_selected && m_is_active_pane;
    bool const is_hovered = (option.state & QStyle::State_MouseOver) != 0;
    bool const is_current = index.data(ROW_IS_CURRENT_ROLE).toBool();
    bool const mic_active = index.data(ROW_MIC_ACTIVE_ROLE).toBool();
    bool const is_collapsed = index.data(ROW_IS_COLLAPSED_ROLE).toBool();
    bool const is_live_on_desk = index.data(ROW_IS_LIVE_ON_DESK_ROLE).toBool();
    bool const is_in_other_window = index.data(ROW_IN_OTHER_WINDOW_ROLE).toBool();
    auto const session_mode = static_cast<BlujayTabTree::FolderMode>(index.data(ROW_SESSION_MODE_ROLE).toInt());
    int const audio_state = index.data(ROW_AUDIO_ROLE).toInt();
    int const shortcut_number = index.data(ROW_NUMBER_ROLE).toInt();
    bool const is_active_number_folder = index.data(ROW_IS_ACTIVE_NUMBER_FOLDER_ROLE).toBool();
    bool const number_is_scoped = index.data(ROW_NUMBER_IS_SCOPED_ROLE).toBool();
    auto const row_kind = static_cast<BlujayOverlayRowKind>(index.data(ROW_KIND_ROLE).toInt());
    qreal const compact = m_compact_progress;
    qreal const expand = 1.0 - compact;
    bool const row_supports_chevron = row_has_chevron(index);

    int const row_left = option.rect.left() + m_left_gutter;
    bool const is_editing_address = index.row() == m_editing_row && m_editing_mode == EditingMode::Address;
    qreal const header_top = option.rect.top() + 2.0;
    qreal const header_height = is_editing_address ? 38.0 : (option.rect.height() - 4.0);
    qreal const header_center_y = header_top + header_height / 2.0;

    // 1-9 shortcut keycap sits in the dedicated left gutter on the Shelf.
    if (m_left_gutter >= LEFT_NUMBER_GUTTER_PX && shortcut_number >= 1 && shortcut_number <= 9) {
        constexpr qreal cap_size = 21.0;
        QRectF cap_rect(option.rect.left() + 4.0, header_center_y - cap_size / 2.0 + 0.5, cap_size, cap_size);
        bool const accent_cap = is_selected || number_is_scoped;
        auto cap_bg = accent_cap
            ? blujay_with_alpha(m_colors.accent, 0.22)
            : blujay_with_alpha(m_colors.text, m_colors.is_dark ? 0.07 : 0.05);
        auto cap_border = accent_cap
            ? blujay_with_alpha(m_colors.accent, 0.65)
            : blujay_with_alpha(m_colors.text, 0.16);
        auto cap_fg = accent_cap ? m_colors.accent : m_colors.muted_text;

        QFont cap_font = option.font;
        cap_font.setPixelSize(11);
        cap_font.setWeight(QFont::DemiBold);
        painter.setPen(QPen(cap_border, 1.0));
        painter.setBrush(cap_bg);
        painter.drawRoundedRect(cap_rect, 6.0, 6.0);
        painter.setFont(cap_font);
        painter.setPen(cap_fg);
        painter.drawText(cap_rect, Qt::AlignCenter, QString::number(shortcut_number));
    }

    // Crisp straight vertical guide lines for nested child tabs and Shelf folder contents.
    if (visual_depth > 0) {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(blujay_with_alpha(m_colors.guide, 0.42), 1));
        for (int level = 1; level <= visual_depth; ++level) {
            int x = row_left + (level - 1) * TREE_INDENT_PX + TREE_INDENT_PX / 2;
            painter.drawLine(x, option.rect.top(), x, option.rect.bottom());
        }
        painter.restore();
    }

    qreal const pill_left = row_left + indent;
    qreal const compact_pill_width = min(40.0, max(28.0, static_cast<qreal>(option.rect.right()) - pill_left - 4.0));
    qreal const full_pill_width = max(compact_pill_width, static_cast<qreal>(option.rect.right()) - pill_left - 4.0);
    // Keep the pill right edge pinned to the right side of the Shelf whenever expanded content is visible,
    // tucking down to the compact 40px icon pill only in the final compact phase after content has faded out.
    qreal const pill_compact = clamp((compact - 0.85) / 0.15, 0.0, 1.0);
    qreal const pill_width = full_pill_width + (compact_pill_width - full_pill_width) * pill_compact;
    QRectF pill(pill_left, option.rect.top() + 2.0, pill_width, option.rect.height() - 4.0);
    constexpr qreal pill_radius = 9.0;

    bool const has_solid_selection = is_selected && !m_colors.selection_border.isValid();

    if (is_selected) {
        if (m_colors.selection_border.isValid()) {
            painter.setPen(QPen(m_colors.selection_border, 1.0));
            painter.setBrush(m_colors.selection);
            painter.drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), pill_radius, pill_radius);
        } else {
            painter.setPen(Qt::NoPen);
            painter.setBrush(m_colors.selection);
            painter.drawRoundedRect(pill, pill_radius, pill_radius);
        }
    } else if (is_hovered) {
        painter.setPen(Qt::NoPen);
        auto hover_fill = m_colors.hover;
        hover_fill.setAlphaF(hover_fill.alphaF() * (m_colors.is_dark ? 0.72 : 0.85));
        painter.setBrush(hover_fill);
        painter.drawRoundedRect(pill, pill_radius, pill_radius);
    } else if (is_current) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(blujay_with_alpha(m_colors.accent, m_colors.is_dark ? 0.11 : 0.09));
        painter.drawRoundedRect(pill, pill_radius, pill_radius);
    } else if (is_active_number_folder) {
        painter.setPen(QPen(blujay_with_alpha(m_colors.accent, 0.48), 1.0));
        painter.setBrush(blujay_with_alpha(m_colors.accent, m_colors.is_dark ? 0.13 : 0.10));
        painter.drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), pill_radius, pill_radius);
    }

    // Crisp vertical accent bar flush inside the left edge for displayed pages:
    // solid for the page active in this window, dotted for a page displayed in another window.
    if (is_current) {
        QRectF bar(pill.left() + 4.0, header_center_y - 8.5, 3.0, 17.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(has_solid_selection ? m_colors.selection_text : m_colors.accent);
        painter.drawRoundedRect(bar, 1.5, 1.5);
    } else if (is_in_other_window) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(has_solid_selection ? blujay_with_alpha(m_colors.selection_text, 0.85) : blujay_with_alpha(m_colors.accent, 0.85));
        qreal const cx = pill.left() + 5.5;
        qreal const cy = header_center_y;
        constexpr qreal r = 1.5;
        painter.drawEllipse(QPointF(cx, cy - 6.5), r, r);
        painter.drawEllipse(QPointF(cx, cy), r, r);
        painter.drawEllipse(QPointF(cx, cy + 6.5), r, r);
    }

    auto primary_color = is_selected ? m_colors.selection_text : m_colors.text;
    auto secondary_color = is_selected ? blujay_with_alpha(m_colors.selection_text, 0.78) : m_colors.muted_text;

    qreal const base_opacity = painter.opacity();

    // Optional chevron for Shelf folders and Desk parent tabs with nested children.
    if (row_supports_chevron && expand > 0.05) {
        QPointF chevron_center(pill.left() + 15.0, header_center_y);
        auto chevron_color = has_solid_selection ? m_colors.selection_text : (is_selected ? secondary_color : m_colors.muted_text);
        qreal openness = (index.row() == m_animated_chevron_row) ? m_animated_chevron_openness : (is_collapsed ? 0.0 : 1.0);
        painter.save();
        if (expand < 0.999)
            painter.setOpacity(base_opacity * expand);
        draw_chevron(painter, chevron_center, openness, chevron_color);
        painter.restore();
    }

    // Icon badge container (smoothly interpolates X between compact 40px pill and expanded pill).
    constexpr qreal badge_size = 24.0;
    constexpr qreal badge_radius = 6.5;
    qreal const compact_icon_x = pill.left() + max(0.0, (compact_pill_width - badge_size) / 2.0);
    qreal const expanded_icon_x = pill.left() + 10.0 + (row_supports_chevron ? 16.0 : 0.0);
    qreal const cursor_x = compact_icon_x + (expanded_icon_x - compact_icon_x) * expand;
    QRectF badge_rect(cursor_x, header_center_y - badge_size / 2.0, badge_size, badge_size);
    bool is_folder_row = row_kind == BlujayOverlayRowKind::ShelfFolder || row_kind == BlujayOverlayRowKind::DeskFolder;
    auto folder_accent = is_folder_row ? session_mode_accent(m_colors, session_mode) : QColor {};
    auto badge_bg = has_solid_selection
        ? blujay_with_alpha(m_colors.selection_text, 0.16)
        : (is_folder_row
                  ? blujay_with_alpha(folder_accent, m_colors.is_dark ? (is_selected ? 0.22 : 0.14) : (is_selected ? 0.16 : 0.11))
                  : blujay_with_alpha(m_colors.text, m_colors.is_dark ? (is_selected ? 0.10 : 0.07) : (is_selected ? 0.06 : 0.05)));

    painter.save();
    auto icon = index.data(Qt::DecorationRole).value<QIcon>();
    if (!icon.isNull() && !is_folder_row) {
        draw_favicon_badge(painter, badge_rect, badge_radius, icon, badge_bg, has_solid_selection);
    } else {
        painter.setPen(Qt::NoPen);
        painter.setBrush(badge_bg);
        painter.drawRoundedRect(badge_rect, badge_radius, badge_radius);
        bool is_verbatim_search = index.data(ROW_IS_VERBATIM_SEARCH_ROLE).toBool();
        auto glyph_color = has_solid_selection
            ? m_colors.selection_text
            : (is_folder_row
                      ? folder_accent
                      : ((row_kind == BlujayOverlayRowKind::Go || is_verbatim_search) ? m_colors.accent : (is_selected ? secondary_color : m_colors.muted_text)));
        draw_fallback_row_icon(painter, badge_rect, row_kind, is_collapsed, glyph_color);
    }
    painter.restore();

    if (compact > 0.01 && is_live_on_desk) {
        painter.save();
        if (compact < 0.999)
            painter.setOpacity(base_opacity * compact);
        QColor dot_color = has_solid_selection ? m_colors.selection_text : m_colors.accent;
        painter.setPen(Qt::NoPen);
        painter.setBrush(dot_color);
        painter.drawEllipse(QPointF(pill.left() + compact_pill_width - 5.5, pill.top() + 6.5), 2.5, 2.5);
        painter.restore();
    }

    qreal const content_alpha = clamp((expand - 0.15) / 0.85, 0.0, 1.0);
    if (content_alpha <= 0.01)
        return;

    // While this row is being renamed in place, let the floating QLineEdit own the label area cleanly.
    if (index.row() == m_editing_row && m_editing_mode == EditingMode::Rename)
        return;

    painter.save();
    if (compact > 0.001) {
        painter.setClipRect(pill.adjusted(0.0, 0.0, -4.0, 0.0), Qt::IntersectClip);
        painter.setOpacity(base_opacity * content_alpha);
    }

    // Right-aligned accessories (laid out right-to-left so text elides cleanly before touching them).
    qreal right_edge = pill.right() - 10.0;

    // Subtle close (×) button revealed on hover for Desk tab rows.
    if (is_hovered && row_has_hover_close(index)) {
        auto close_rect = QRectF(close_button_rect_for(option.rect));
        bool close_hovered = m_hovered_pos.x() >= 0 && close_rect.contains(m_hovered_pos);
        if (close_hovered) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(has_solid_selection
                    ? blujay_with_alpha(m_colors.selection_text, 0.24)
                    : blujay_with_alpha(m_colors.text, m_colors.is_dark ? 0.16 : 0.12));
            painter.drawRoundedRect(close_rect, 6.0, 6.0);
        }
        auto x_color = has_solid_selection
            ? (close_hovered ? m_colors.selection_text : blujay_with_alpha(m_colors.selection_text, 0.78))
            : (close_hovered ? m_colors.text : secondary_color);
        auto c = close_rect.center();
        painter.setPen(QPen(x_color, 1.45, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(c.x() - 3.5, c.y() - 3.5), QPointF(c.x() + 3.5, c.y() + 3.5));
        painter.drawLine(QPointF(c.x() + 3.5, c.y() - 3.5), QPointF(c.x() - 3.5, c.y() + 3.5));
        right_edge = close_rect.left() - 6.0;
    }

    auto draw_pill = [&](QString const& text, QColor const& bg, QColor const& fg, QColor const& border = Qt::transparent, qreal min_w = 0.0, qreal radius = 6.0) {
        QFont pill_font = option.font;
        pill_font.setPixelSize(10);
        pill_font.setWeight(QFont::DemiBold);
        QFontMetrics fm(pill_font);
        qreal w = max(min_w, std::ceil(blujay_measure_vector_symbol_text(text, pill_font, fm)) + 12.0);
        qreal h = 19.0;
        QRectF r(right_edge - w, header_center_y - h / 2.0, w, h);

        if (border.alpha() > 0)
            painter.setPen(QPen(border, 1.0));
        else
            painter.setPen(Qt::NoPen);
        painter.setBrush(bg);
        painter.drawRoundedRect(r, radius, radius);

        blujay_draw_vector_symbol_text(painter, r, Qt::AlignCenter, text, pill_font, fm, fg);
        right_edge = r.left() - 6.0;
    };

    // Screen sharing comes first, as the user has to be able to see and stop it.
    if (row_has_stop_sharing(index)) {
        auto button_rect = QRectF(stop_sharing_button_rect_for(option.rect, index));
        bool button_hovered = m_hovered_pos.x() >= 0 && button_rect.contains(m_hovered_pos);
        QColor sharing_color(235, 92, 92);
        auto fg = has_solid_selection ? m_colors.selection_text : sharing_color;
        painter.setPen(QPen(blujay_with_alpha(fg, 0.6), 1.0));
        painter.setBrush(blujay_with_alpha(fg, button_hovered ? 0.34 : 0.0));
        painter.drawRoundedRect(button_rect.adjusted(0.5, 0.5, -0.5, -0.5), 6.0, 6.0);
        QFont button_font = option.font;
        button_font.setPixelSize(11);
        button_font.setWeight(QFont::DemiBold);
        painter.setFont(button_font);
        painter.setPen(fg);
        painter.drawText(button_rect, Qt::AlignCenter, tr("Stop"));
        right_edge = button_rect.left() - 6.0;
        draw_pill(QStringLiteral("● ") + tr("Sharing"), blujay_with_alpha(fg, 0.18), fg, Qt::transparent, 0.0, 9.5);
    }

    // ↵ keycap on the selected row while filtering so the active Enter target is unmistakable across both panes.
    if (is_selected && (m_is_filtering || row_kind == BlujayOverlayRowKind::Go)) {
        auto cap_bg = has_solid_selection ? blujay_with_alpha(m_colors.selection_text, 0.16) : blujay_with_alpha(m_colors.accent, 0.14);
        auto cap_border = has_solid_selection ? blujay_with_alpha(m_colors.selection_text, 0.34) : blujay_with_alpha(m_colors.accent, 0.35);
        draw_pill(QStringLiteral("↵"), cap_bg, has_solid_selection ? m_colors.selection_text : m_colors.accent, cap_border, 22.0, 6.0);
    }

    auto draw_session_mode_pill = [&]() {
        if (session_mode == BlujayTabTree::FolderMode::Default)
            return;
        bool is_private = session_mode == BlujayTabTree::FolderMode::Private;
        QColor mode_accent = session_mode_accent(m_colors, session_mode);
        auto pill_bg = has_solid_selection
            ? blujay_with_alpha(m_colors.selection_text, 0.20)
            : blujay_with_alpha(mode_accent, m_colors.is_dark ? 0.22 : 0.13);
        auto pill_fg = has_solid_selection ? m_colors.selection_text : mode_accent;
        auto pill_border = has_solid_selection
            ? blujay_with_alpha(m_colors.selection_text, 0.34)
            : blujay_with_alpha(mode_accent, 0.42);
        draw_pill(is_private ? QStringLiteral("Private") : QStringLiteral("Isolated"), pill_bg, pill_fg, pill_border, 0.0, 9.5);
    };

    // Private / Isolated pill of a folder, standalone Desk tab, or Shelf bookmark.
    if (is_folder_row || row_kind == BlujayOverlayRowKind::OpenTab || row_kind == BlujayOverlayRowKind::Bookmark)
        draw_session_mode_pill();

    // Subtle live accent dot on Shelf items that are already active on the Desk.
    if (row_kind == BlujayOverlayRowKind::Bookmark && is_live_on_desk) {
        qreal dot_r = 3.2;
        QPointF dot_center(right_edge - dot_r, header_center_y);
        painter.setPen(Qt::NoPen);
        painter.setBrush(has_solid_selection ? m_colors.selection_text : m_colors.accent);
        painter.drawEllipse(dot_center, dot_r, dot_r);
        right_edge -= dot_r * 2.0 + 8.0;
    }

    // Favicons of what a collapsed folder or parent tab holds, so that it can be recognized without opening it.
    if (auto content_icons = index.data(ROW_CONTENT_ICONS_ROLE).value<QList<QIcon>>(); !content_icons.isEmpty()) {
        constexpr qreal icon_size = 18.0;
        constexpr qreal icon_gap = 5.0;
        constexpr qreal icon_radius = 5.0;
        // Never take more than about a third of the row, so that the title stays readable in a narrow pane.
        auto fitting = static_cast<int>(pill.width() * 0.34 / (icon_size + icon_gap));
        auto count = min(static_cast<int>(content_icons.size()), clamp(fitting, 1, MAX_CONTENT_ICONS));
        qreal x = right_edge - count * icon_size - (count - 1) * icon_gap;
        right_edge = x - 8.0;
        auto icon_bg = has_solid_selection ? blujay_with_alpha(m_colors.selection_text, 0.16) : blujay_with_alpha(m_colors.text, m_colors.is_dark ? 0.07 : 0.05);
        for (int i = 0; i < count; ++i) {
            QRectF rect(x, header_center_y - icon_size / 2.0, icon_size, icon_size);
            if (content_icons[i].isNull())
                draw_fallback_row_icon(painter, rect, BlujayOverlayRowKind::OpenTab, false, secondary_color);
            else
                draw_favicon_badge(painter, rect, icon_radius, content_icons[i], icon_bg, has_solid_selection);
            x += icon_size + icon_gap;
        }
    }

    // Audio / Mic live badges on the Desk.
    if (audio_state == AUDIO_STATE_PLAYING) {
        auto bg = has_solid_selection ? blujay_with_alpha(m_colors.selection_text, 0.18) : blujay_with_alpha(m_colors.accent, 0.18);
        auto fg = has_solid_selection ? m_colors.selection_text : m_colors.accent;
        draw_pill(QStringLiteral("♪ Playing"), bg, fg, Qt::transparent, 0.0, 9.5);
    } else if (audio_state == AUDIO_STATE_MUTED) {
        auto bg = has_solid_selection ? blujay_with_alpha(m_colors.selection_text, 0.14) : blujay_with_alpha(m_colors.text, is_selected ? 0.10 : 0.08);
        draw_pill(QStringLiteral("Muted"), bg, secondary_color, Qt::transparent, 0.0, 9.5);
    }

    if (mic_active) {
        QColor mic_color(235, 92, 92);
        auto bg = has_solid_selection ? blujay_with_alpha(m_colors.selection_text, 0.18) : blujay_with_alpha(mic_color, 0.18);
        auto fg = has_solid_selection ? m_colors.selection_text : mic_color;
        draw_pill(QStringLiteral("● Mic"), bg, fg, Qt::transparent, 0.0, 9.5);
    }

    if (depth > MAX_VISUAL_TREE_DEPTH) {
        auto bg = has_solid_selection ? blujay_with_alpha(m_colors.selection_text, 0.16) : blujay_with_alpha(m_colors.text, is_selected ? 0.10 : 0.08);
        draw_pill(QStringLiteral("↳%1").arg(depth), bg, secondary_color, Qt::transparent, 0.0, 6.0);
    }

    // Title filling remaining horizontal space cleanly.
    qreal text_left = badge_rect.right() + 10.0;
    qreal available_w = right_edge - text_left - 4.0;
    if (available_w <= 12.0) {
        painter.restore();
        return;
    }

    auto parent_prefix = index.data(ROW_PARENT_PREFIX_ROLE).toString();
    auto title = index.data(ROW_TITLE_ROLE).toString();
    if (title.isEmpty())
        title = index.data(Qt::DisplayRole).toString();

    QFont prefix_font = option.font;
    prefix_font.setPixelSize(12);
    prefix_font.setWeight(QFont::Normal);
    QFontMetrics prefix_metrics(prefix_font);

    if (!parent_prefix.isEmpty() && available_w > 110.0) {
        auto elided_prefix = prefix_metrics.elidedText(parent_prefix, Qt::ElideRight, qRound(available_w * 0.34));
        int pw = prefix_metrics.horizontalAdvance(elided_prefix);
        painter.setFont(prefix_font);
        painter.setPen(secondary_color);
        painter.drawText(QRectF(text_left, header_top, pw + 2.0, header_height), Qt::AlignVCenter | Qt::AlignLeft, elided_prefix);
        text_left += pw;
        available_w -= pw;
    }

    QFont title_font = option.font;
    title_font.setPixelSize(13);
    bool emphasize = is_selected || is_current || is_folder_row;
    title_font.setWeight(emphasize ? QFont::DemiBold : QFont::Medium);
    QFontMetrics title_metrics(title_font);

    auto elided_title = title_metrics.elidedText(title, Qt::ElideRight, qRound(available_w));
    painter.setFont(title_font);
    painter.setPen(primary_color);
    painter.drawText(QRectF(text_left, header_top, available_w, header_height), Qt::AlignVCenter | Qt::AlignLeft, elided_title);
    painter.restore();
}

BlujayOverlayList::BlujayOverlayList(BlujayOverlayPane pane, QWidget* parent)
    : QListWidget(parent)
    , m_pane(pane)
{
    setFocusPolicy(Qt::NoFocus);
    setUniformItemSizes(false);
    setMouseTracking(true);
    viewport()->setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_Hover, true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setTextElideMode(Qt::ElideRight);
    setIconSize({ 24, 24 });
    setDragEnabled(true);
    setAcceptDrops(true);
    setDropIndicatorShown(false);
    setDragDropMode(QAbstractItemView::DragDrop);
    setDefaultDropAction(Qt::MoveAction);
    setSelectionMode(QAbstractItemView::SingleSelection);

    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        if (m_animation_kind != AnimationKind::None)
            stop_animations();
    });
}

void BlujayOverlayList::set_colors(BlujayOverlayColors const& colors)
{
    m_colors = colors;
    viewport()->update();
}

void BlujayOverlayList::set_drag_drop_enabled(bool enabled)
{
    m_drag_drop_enabled = enabled;
    setDragEnabled(enabled);
    setAcceptDrops(enabled);
    clear_drop_indicator();
}

void BlujayOverlayList::clear_middle_press()
{
    m_middle_pressed_row = -1;
}

int BlujayOverlayList::last_descendant_row(int parent_row) const
{
    if (parent_row < 0 || parent_row >= count())
        return parent_row;
    int parent_depth = item(parent_row)->data(ROW_DEPTH_ROLE).toInt();
    int last_row = parent_row;
    for (int r = parent_row + 1; r < count(); ++r) {
        auto* candidate = item(r);
        if (!candidate || candidate->data(ROW_IS_HEADER_ROLE).toBool() || candidate->data(ROW_IS_EMPTY_STATE_ROLE).toBool())
            break;
        if (candidate->data(ROW_DEPTH_ROLE).toInt() <= parent_depth)
            break;
        last_row = r;
    }
    return last_row;
}

void BlujayOverlayList::paint_item_row(QPainter& painter, int row, QPoint offset, bool allow_hover) const
{
    if (row < 0 || row >= count() || !itemDelegate())
        return;
    auto* list_item = item(row);
    if (!list_item)
        return;
    QStyleOptionViewItem option;
    option.initFrom(this);
    // initFrom(this) inherits widget-level hover/selection/focus flags; set per-item states explicitly so
    // hovering the list widget doesn't paint every row with a hover highlight during animations.
    option.state &= ~(QStyle::State_MouseOver | QStyle::State_Selected | QStyle::State_HasFocus);
    option.font = font();
    option.rect = visualItemRect(list_item).translated(offset);
    option.state |= QStyle::State_Enabled;
    if (list_item == currentItem() || list_item->isSelected())
        option.state |= QStyle::State_Selected;
    if (allow_hover && underMouse()) {
        auto cursor_pos = viewport()->mapFromGlobal(QCursor::pos());
        if (option.rect.contains(cursor_pos))
            option.state |= QStyle::State_MouseOver;
    }
    itemDelegate()->paint(&painter, option, indexFromItem(list_item));
}

BlujayOverlayList::SubtreeCollapseSnapshot BlujayOverlayList::capture_subtree_for_collapse(int parent_row) const
{
    SubtreeCollapseSnapshot snapshot;
    if (parent_row < 0 || parent_row >= count() || viewport()->width() <= 0 || viewport()->height() <= 0)
        return snapshot;

    int last_child = last_descendant_row(parent_row);
    if (last_child <= parent_row)
        return snapshot;

    int const anchor_y = visualItemRect(item(parent_row)).bottom() + 1;
    int const last_bottom = visualItemRect(item(last_child)).bottom() + 1;
    int const vp_w = viewport()->width();
    int const vp_h = viewport()->height();
    if (anchor_y >= vp_h || last_bottom <= 0)
        return snapshot;

    int const full_span = max(0, last_bottom - anchor_y);
    int const span = min(full_span, max(0, vp_h - max(0, anchor_y)));
    if (span <= 0)
        return snapshot;

    auto dpr = viewport()->devicePixelRatioF();
    QPixmap pixmap(QSize(qRound(vp_w * dpr), qRound(span * dpr)));
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    for (int r = parent_row + 1; r <= last_child; ++r) {
        auto rect = visualItemRect(item(r)).translated(0, -anchor_y);
        if (rect.bottom() < 0 || rect.top() > span)
            continue;
        paint_item_row(painter, r, QPoint(0, -anchor_y), false);
    }

    snapshot.children_pixmap = AK::move(pixmap);
    snapshot.span = span;
    snapshot.valid = true;
    return snapshot;
}

BlujayOverlayList::RowRemovalSnapshot BlujayOverlayList::capture_rows_for_removal(int first_row, int last_row) const
{
    RowRemovalSnapshot snapshot;
    if (count() == 0 || first_row < 0 || first_row >= count() || viewport()->width() <= 0 || viewport()->height() <= 0)
        return snapshot;

    last_row = clamp(last_row, first_row, count() - 1);

    // If removing [first_row .. last_row] leaves a section/age header directly above with no remaining rows under it,
    // fold that header out together with the removed rows.
    if (first_row > 0 && item(first_row - 1)->data(ROW_IS_HEADER_ROLE).toBool()) {
        bool next_is_header_or_end = (last_row + 1 >= count()) || item(last_row + 1)->data(ROW_IS_HEADER_ROLE).toBool();
        if (next_is_header_or_end)
            --first_row;
    }

    int const top_y = visualItemRect(item(first_row)).top();
    int const bottom_y = visualItemRect(item(last_row)).bottom() + 1;
    int const vp_w = viewport()->width();
    int const vp_h = viewport()->height();
    if (top_y >= vp_h || bottom_y <= 0)
        return snapshot;

    int const clamped_top = max(0, top_y);
    int const clamped_bottom = min(vp_h, bottom_y);
    int const span = max(0, clamped_bottom - clamped_top);
    if (span <= 0)
        return snapshot;

    auto dpr = viewport()->devicePixelRatioF();
    QPixmap pixmap(QSize(qRound(vp_w * dpr), qRound(span * dpr)));
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    for (int r = first_row; r <= last_row; ++r) {
        auto rect = visualItemRect(item(r)).translated(0, -clamped_top);
        if (rect.bottom() < 0 || rect.top() > span)
            continue;
        paint_item_row(painter, r, QPoint(0, -clamped_top), false);
    }

    snapshot.rows_pixmap = AK::move(pixmap);
    snapshot.first_row = first_row;
    snapshot.anchor_y = clamped_top;
    snapshot.span = span;
    snapshot.valid = true;
    return snapshot;
}

void BlujayOverlayList::paint_highlight_pulse(QPainter& painter, QRect const& clip_rect, QPoint offset) const
{
    if (!is_pulsing() || m_pulse_first_row < 0 || m_pulse_first_row >= count())
        return;

    qreal const intensity = Motion::there_and_back(m_pulse_progress, 0.25);
    if (intensity <= 0.005)
        return;

    auto const accent = m_colors.accent.isValid() ? m_colors.accent : palette().color(QPalette::Highlight);
    int const gutter = m_pane == BlujayOverlayPane::Shelf ? LEFT_NUMBER_GUTTER_PX : DESK_LEFT_GUTTER_PX;
    auto const* delegate = dynamic_cast<OverlayRowDelegate const*>(itemDelegate());
    bool const is_compact = delegate && delegate->is_compact_mode();

    int const last = min(m_pulse_last_row, count() - 1);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setClipRect(clip_rect, Qt::IntersectClip);
    painter.setBrush(blujay_with_alpha(accent, (m_colors.is_dark ? 0.26 : 0.18) * intensity));
    painter.setPen(QPen(blujay_with_alpha(accent, 0.65 * intensity), 1.2));

    for (int r = m_pulse_first_row; r <= last; ++r) {
        auto* list_item = item(r);
        if (!list_item || !(list_item->flags() & Qt::ItemIsSelectable))
            continue;
        auto rect = visualItemRect(list_item).translated(offset);
        if (!rect.intersects(clip_rect))
            continue;
        int visual_depth = qMin(list_item->data(ROW_DEPTH_ROLE).toInt(), MAX_VISUAL_TREE_DEPTH);
        qreal pill_left = rect.left() + gutter + visual_depth * TREE_INDENT_PX;
        qreal pill_width = is_compact
            ? min(40.0, max(28.0, static_cast<qreal>(rect.right()) - pill_left - 4.0))
            : max(28.0, static_cast<qreal>(rect.right()) - pill_left - 4.0);
        QRectF pill(pill_left + 0.6, rect.top() + 2.6, max(1.0, pill_width - 1.2), max(1.0, rect.height() - 5.2));
        painter.drawRoundedRect(pill, 9.0, 9.0);
    }
    painter.restore();
}

void BlujayOverlayList::start_highlight_pulse(int first_row, int last_row)
{
    stop_highlight_pulse();
    if (!isVisible() || first_row < 0 || first_row >= count())
        return;

    m_pulse_first_row = first_row;
    m_pulse_last_row = clamp(last_row, first_row, count() - 1);
    m_pulse_progress = 0.0;

    if (!m_pulse_animation) {
        m_pulse_animation = new QVariantAnimation(this);
        m_pulse_animation->setStartValue(0.0);
        m_pulse_animation->setEndValue(1.0);
        m_pulse_animation->setEasingCurve(QEasingCurve::Linear);
        connect(m_pulse_animation, &QVariantAnimation::valueChanged, this, [this](QVariant const& value) {
            m_pulse_progress = value.toReal();
            viewport()->update();
        });
        connect(m_pulse_animation, &QVariantAnimation::finished, this, [this] {
            m_pulse_first_row = -1;
            m_pulse_last_row = -1;
            m_pulse_progress = 1.0;
            viewport()->update();
        });
    }
    m_pulse_animation->setDuration(SAVE_HIGHLIGHT_PULSE_MS);
    m_pulse_animation->start();
    viewport()->update();
}

void BlujayOverlayList::stop_highlight_pulse()
{
    if (m_pulse_animation && m_pulse_animation->state() == QAbstractAnimation::Running)
        m_pulse_animation->stop();
    bool was_pulsing = m_pulse_first_row >= 0;
    m_pulse_first_row = -1;
    m_pulse_last_row = -1;
    m_pulse_progress = 1.0;
    if (was_pulsing)
        viewport()->update();
}

QPixmap BlujayOverlayList::capture_viewport_snapshot() const
{
    int const vp_w = viewport()->width();
    int const vp_h = viewport()->height();
    if (vp_w <= 0 || vp_h <= 0)
        return {};

    auto dpr = viewport()->devicePixelRatioF();
    QPixmap pixmap(QSize(qRound(vp_w * dpr), qRound(vp_h * dpr)));
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    QRect vp_rect(0, 0, vp_w, vp_h);
    for (int r = 0; r < count(); ++r) {
        if (!visualItemRect(item(r)).intersects(vp_rect))
            continue;
        paint_item_row(painter, r, {}, false);
    }
    return pixmap;
}

void BlujayOverlayList::update_delegate_chevron_for_animation()
{
    auto* delegate = dynamic_cast<OverlayRowDelegate*>(itemDelegate());
    if (!delegate)
        return;
    if (m_animation_kind == AnimationKind::Expand && m_anim_parent_row >= 0)
        delegate->set_animated_chevron(m_anim_parent_row, m_animation_progress);
    else if (m_animation_kind == AnimationKind::Collapse && m_anim_parent_row >= 0)
        delegate->set_animated_chevron(m_anim_parent_row, 1.0 - m_animation_progress);
    else
        delegate->clear_animated_chevron();
}

void BlujayOverlayList::start_list_animation(AnimationKind kind, int duration_ms)
{
    m_animation_kind = kind;
    m_animation_progress = 0.0;
    update_delegate_chevron_for_animation();

    if (!m_animation) {
        m_animation = new QVariantAnimation(this);
        m_animation->setStartValue(0.0);
        m_animation->setEndValue(1.0);
        m_animation->setEasingCurve(Motion::enter_easing());
        connect(m_animation, &QVariantAnimation::valueChanged, this, [this](QVariant const& value) {
            m_animation_progress = value.toReal();
            update_delegate_chevron_for_animation();
            viewport()->update();
        });
        connect(m_animation, &QVariantAnimation::finished, this, [this] {
            m_animation_kind = AnimationKind::None;
            m_animation_progress = 1.0;
            m_anim_parent_row = -1;
            m_anim_last_child_row = -1;
            m_anim_span = 0;
            m_anim_full_span = 0;
            m_anim_direction = 0;
            m_anim_pixmap = {};
            update_delegate_chevron_for_animation();
            viewport()->update();
        });
    }
    m_animation->setDuration(duration_ms);
    m_animation->start();
    viewport()->update();
}

void BlujayOverlayList::animate_expand(int parent_row)
{
    stop_animations();
    if (!isVisible() || parent_row < 0 || parent_row >= count() || viewport()->height() <= 0)
        return;

    int last_child = last_descendant_row(parent_row);
    int const anchor_y = visualItemRect(item(parent_row)).bottom() + 1;
    int const vp_h = viewport()->height();
    int const full_span = last_child > parent_row ? max(0, visualItemRect(item(last_child)).bottom() + 1 - anchor_y) : 0;
    int const span = anchor_y < vp_h ? min(full_span, max(0, vp_h - max(0, anchor_y))) : 0;

    m_anim_parent_row = parent_row;
    m_anim_last_child_row = last_child;
    m_anim_full_span = full_span;
    m_anim_span = span;
    m_anim_pixmap = {};
    start_list_animation(AnimationKind::Expand, FOLDER_EXPAND_DURATION_MS);
}

void BlujayOverlayList::animate_collapse(int parent_row, SubtreeCollapseSnapshot snapshot)
{
    stop_animations();
    if (!isVisible() || parent_row < 0 || parent_row >= count() || viewport()->height() <= 0)
        return;

    m_anim_parent_row = parent_row;
    m_anim_last_child_row = parent_row;
    m_anim_anchor_y = 0;
    m_anim_span = snapshot.valid ? snapshot.span : 0;
    m_anim_full_span = m_anim_span;
    m_anim_pixmap = snapshot.valid ? AK::move(snapshot.children_pixmap) : QPixmap {};
    start_list_animation(AnimationKind::Collapse, FOLDER_COLLAPSE_DURATION_MS);
}

void BlujayOverlayList::animate_rows_removed(RowRemovalSnapshot snapshot)
{
    stop_animations();
    if (!isVisible() || !snapshot.valid || snapshot.span <= 0 || snapshot.rows_pixmap.isNull() || viewport()->height() <= 0)
        return;

    m_anim_parent_row = clamp(snapshot.first_row, 0, count());
    m_anim_last_child_row = m_anim_parent_row;
    m_anim_anchor_y = snapshot.anchor_y;
    m_anim_span = snapshot.span;
    m_anim_full_span = snapshot.span;
    m_anim_pixmap = AK::move(snapshot.rows_pixmap);
    start_list_animation(AnimationKind::RemoveRows, ROW_REMOVE_DURATION_MS);
}

void BlujayOverlayList::animate_rows_inserted(int first_row, int last_row, bool with_highlight_pulse)
{
    stop_animations();
    if (!isVisible() || first_row < 0 || first_row >= count() || viewport()->height() <= 0)
        return;

    last_row = clamp(last_row, first_row, count() - 1);
    int const anchor_y = visualItemRect(item(first_row)).top();
    int const vp_h = viewport()->height();
    int const full_span = max(0, visualItemRect(item(last_row)).bottom() + 1 - anchor_y);
    int const span = anchor_y < vp_h ? min(full_span, max(0, vp_h - max(0, anchor_y))) : 0;
    if (span <= 0) {
        if (with_highlight_pulse)
            start_highlight_pulse(first_row, last_row);
        return;
    }

    m_anim_parent_row = first_row;
    m_anim_last_child_row = last_row;
    m_anim_anchor_y = anchor_y;
    m_anim_full_span = full_span;
    m_anim_span = span;
    m_anim_pixmap = {};
    start_list_animation(AnimationKind::InsertRows, ROW_INSERT_DURATION_MS);
    if (with_highlight_pulse)
        start_highlight_pulse(first_row, last_row);
}

void BlujayOverlayList::animate_horizontal_transition(int direction, QPixmap outgoing)
{
    stop_animations();
    if (!isVisible() || direction == 0 || outgoing.isNull())
        return;

    m_anim_direction = direction > 0 ? 1 : -1;
    m_anim_pixmap = AK::move(outgoing);
    m_anim_parent_row = -1;
    m_anim_last_child_row = -1;
    m_anim_anchor_y = 0;
    m_anim_span = 0;
    m_anim_full_span = 0;
    start_list_animation(AnimationKind::HorizontalSlide, SCOPE_STEP_DURATION_MS);
}

void BlujayOverlayList::stop_animations()
{
    stop_highlight_pulse();
    if (m_animation && m_animation->state() == QAbstractAnimation::Running)
        m_animation->stop();
    bool was_animating = m_animation_kind != AnimationKind::None;
    m_animation_kind = AnimationKind::None;
    m_animation_progress = 1.0;
    m_anim_parent_row = -1;
    m_anim_last_child_row = -1;
    m_anim_anchor_y = 0;
    m_anim_span = 0;
    m_anim_full_span = 0;
    m_anim_direction = 0;
    m_anim_pixmap = {};
    update_delegate_chevron_for_animation();
    if (was_animating)
        viewport()->update();
}

bool BlujayOverlayList::is_animating() const
{
    return m_animation_kind != AnimationKind::None;
}

bool BlujayOverlayList::is_pulsing() const
{
    return m_pulse_first_row >= 0 && m_pulse_animation && m_pulse_animation->state() == QAbstractAnimation::Running;
}

void BlujayOverlayList::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        m_left_press_pos = event->position().toPoint();
        m_did_drag = false;
        if (!itemAt(m_left_press_pos) && on_empty_clicked)
            on_empty_clicked();
    } else if (event->button() == Qt::MiddleButton) {
        auto* item = itemAt(event->position().toPoint());
        m_middle_pressed_row = (item && (item->flags() & Qt::ItemIsSelectable)) ? row(item) : -1;
        event->accept();
        return;
    }
    QListWidget::mousePressEvent(event);
}

void BlujayOverlayList::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::MiddleButton) {
        auto pressed_row = m_middle_pressed_row;
        m_middle_pressed_row = -1;
        auto* item = itemAt(event->position().toPoint());
        if (item && row(item) == pressed_row && (item->flags() & Qt::ItemIsSelectable) && on_item_middle_clicked)
            on_item_middle_clicked(*item);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && !m_did_drag) {
        auto pos = event->position().toPoint();
        if (auto* item = itemAt(pos); item && (item->flags() & Qt::ItemIsSelectable) && on_item_clicked) {
            QListWidget::mouseReleaseEvent(event);
            on_item_clicked(*item, pos);
            return;
        }
    }
    QListWidget::mouseReleaseEvent(event);
}

void BlujayOverlayList::mouseMoveEvent(QMouseEvent* event)
{
    if (on_hover_moved)
        on_hover_moved(event->position().toPoint());
    QListWidget::mouseMoveEvent(event);
}

void BlujayOverlayList::leaveEvent(QEvent* event)
{
    if (on_hover_moved)
        on_hover_moved({ -1, -1 });
    QListWidget::leaveEvent(event);
}

void BlujayOverlayList::contextMenuEvent(QContextMenuEvent* event)
{
    auto* item = itemAt(event->pos());
    if (item && (item->flags() & Qt::ItemIsSelectable) && on_item_context_menu) {
        on_item_context_menu(*item, event->globalPos());
        event->accept();
        return;
    }
    QListWidget::contextMenuEvent(event);
}

void BlujayOverlayList::startDrag(Qt::DropActions)
{
    if (!m_drag_drop_enabled)
        return;
    stop_animations();
    auto* item = currentItem();
    if (!item || !(item->flags() & Qt::ItemIsSelectable))
        return;

    auto kind = static_cast<BlujayOverlayRowKind>(item->data(ROW_KIND_ROLE).toInt());
    auto* mime = new QMimeData;
    if (m_pane == BlujayOverlayPane::Desk && kind == BlujayOverlayRowKind::OpenTab && item->data(ROW_TAB_PTR_ROLE).isValid()) {
        mime->setData(MIME_DESK_TAB, QByteArray::number(item->data(ROW_TAB_PTR_ROLE).toULongLong()));
    } else if (m_pane == BlujayOverlayPane::Desk && kind == BlujayOverlayRowKind::DeskFolder && item->data(ROW_DESK_FOLDER_ID_ROLE).isValid()) {
        mime->setData(MIME_DESK_FOLDER, QByteArray::number(item->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong()));
    } else if (m_pane == BlujayOverlayPane::Shelf && (kind == BlujayOverlayRowKind::Bookmark || kind == BlujayOverlayRowKind::ShelfFolder)) {
        auto shelf_id = item->data(ROW_SHELF_ID_ROLE).toString();
        if (shelf_id.isEmpty()) {
            delete mime;
            return;
        }
        mime->setData(MIME_SHELF_ITEM, shelf_id.toUtf8());
    } else {
        delete mime;
        return;
    }

    m_did_drag = true;

    // Render a clean translucent floating pill preview for the dragged row.
    auto label = item->data(ROW_TITLE_ROLE).toString();
    if (label.isEmpty())
        label = item->text();
    QFont drag_font = font();
    drag_font.setPixelSize(13);
    drag_font.setWeight(QFont::DemiBold);
    QFontMetrics fm(drag_font);
    auto elided = fm.elidedText(label, Qt::ElideRight, 240);
    QSize pill_size(fm.horizontalAdvance(elided) + 28, 32);
    QPixmap preview(pill_size * devicePixelRatioF());
    preview.setDevicePixelRatio(devicePixelRatioF());
    preview.fill(Qt::transparent);
    {
        QPainter p(&preview);
        p.setRenderHint(QPainter::Antialiasing);
        auto bg = m_colors.selection.isValid() ? blujay_with_alpha(m_colors.selection, 0.92) : QColor(60, 120, 220, 230);
        auto fg = m_colors.selection_text.isValid() ? m_colors.selection_text : QColor(Qt::white);
        if (m_colors.selection_border.isValid()) {
            p.setPen(QPen(m_colors.selection_border, 1.0));
            p.setBrush(bg);
            p.drawRoundedRect(QRectF(0.5, 0.5, pill_size.width() - 1.0, pill_size.height() - 1.0), 9.0, 9.0);
        } else {
            p.setPen(Qt::NoPen);
            p.setBrush(bg);
            p.drawRoundedRect(QRectF(0, 0, pill_size.width(), pill_size.height()), 9.0, 9.0);
        }
        p.setFont(drag_font);
        p.setPen(fg);
        p.drawText(QRect(14, 0, pill_size.width() - 28, pill_size.height()), Qt::AlignVCenter | Qt::AlignLeft, elided);
    }

    auto* drag = new QDrag(this);
    drag->setMimeData(mime);
    drag->setPixmap(preview);
    drag->setHotSpot(QPoint(16, pill_size.height() / 2));
    drag->exec(Qt::MoveAction | Qt::CopyAction, Qt::MoveAction);
}

void BlujayOverlayList::dragEnterEvent(QDragEnterEvent* event)
{
    if (can_accept_mime(event->mimeData())) {
        update_drop_target(event->position().toPoint(), event->mimeData());
        event->acceptProposedAction();
        return;
    }
    event->ignore();
}

void BlujayOverlayList::dragMoveEvent(QDragMoveEvent* event)
{
    if (can_accept_mime(event->mimeData())) {
        update_drop_target(event->position().toPoint(), event->mimeData());
        event->acceptProposedAction();
        return;
    }
    clear_drop_indicator();
    event->ignore();
}

void BlujayOverlayList::dragLeaveEvent(QDragLeaveEvent* event)
{
    clear_drop_indicator();
    QListWidget::dragLeaveEvent(event);
}

void BlujayOverlayList::dropEvent(QDropEvent* event)
{
    if (!can_accept_mime(event->mimeData())) {
        clear_drop_indicator();
        event->ignore();
        return;
    }

    update_drop_target(event->position().toPoint(), event->mimeData());
    auto* target = (m_drop_row >= 0 && m_drop_row < count()) ? item(m_drop_row) : nullptr;
    auto zone = m_drop_zone;
    clear_drop_indicator();

    auto const* mime = event->mimeData();
    if (mime->hasFormat(MIME_DESK_TAB)) {
        bool ok = false;
        auto tab_ptr = static_cast<quintptr>(mime->data(MIME_DESK_TAB).toULongLong(&ok));
        if (ok && tab_ptr != 0 && on_desk_drop)
            on_desk_drop(tab_ptr, target, zone);
        event->acceptProposedAction();
        return;
    }
    if (mime->hasFormat(MIME_DESK_FOLDER)) {
        bool ok = false;
        auto folder_id = static_cast<BlujayTabTree::DeskFolderId>(mime->data(MIME_DESK_FOLDER).toULongLong(&ok));
        if (ok && folder_id != 0 && on_desk_folder_drop)
            on_desk_folder_drop(folder_id, target, zone);
        event->acceptProposedAction();
        return;
    }
    if (mime->hasFormat(MIME_SHELF_ITEM)) {
        auto shelf_id = ak_string_from_qstring(QString::fromUtf8(mime->data(MIME_SHELF_ITEM)));
        if (!shelf_id.is_empty() && on_shelf_drop)
            on_shelf_drop(shelf_id, target, zone);
        event->acceptProposedAction();
        return;
    }
    event->ignore();
}

void BlujayOverlayList::paintEvent(QPaintEvent* event)
{
    if (m_animation_kind != AnimationKind::None) {
        QPainter painter(viewport());
        painter.setRenderHint(QPainter::Antialiasing);
        int const vp_w = viewport()->width();
        int const vp_h = viewport()->height();
        QRect const vp_rect(0, 0, vp_w, vp_h);
        qreal const t = m_animation_progress;

        if (m_animation_kind == AnimationKind::Expand) {
            int const parent_row = clamp(m_anim_parent_row, 0, max(0, count() - 1));
            int const last_child = clamp(m_anim_last_child_row, parent_row, max(0, count() - 1));
            int const anchor_y = (parent_row < count()) ? (visualItemRect(item(parent_row)).bottom() + 1) : 0;
            int const revealed_h = qRound(m_anim_span * t);
            int const trailing_offset = revealed_h - m_anim_full_span;

            for (int r = 0; r <= parent_row && r < count(); ++r) {
                if (visualItemRect(item(r)).intersects(vp_rect))
                    paint_item_row(painter, r, {}, false);
            }

            if (last_child > parent_row && revealed_h > 0) {
                QRect const reveal_clip(0, anchor_y, vp_w, revealed_h);
                painter.save();
                painter.setClipRect(reveal_clip);
                painter.setOpacity(min(1.0, t * 1.25));
                int const drift_y = -qRound(FOLDER_REVEAL_DRIFT_PX * (1.0 - t));
                for (int r = parent_row + 1; r <= last_child && r < count(); ++r) {
                    if (visualItemRect(item(r)).translated(0, drift_y).intersects(reveal_clip))
                        paint_item_row(painter, r, QPoint(0, drift_y), false);
                }
                painter.restore();
            }

            int const trailing_top = anchor_y + revealed_h;
            if (trailing_top < vp_h) {
                QRect const trailing_clip(0, trailing_top, vp_w, vp_h - trailing_top);
                painter.save();
                painter.setClipRect(trailing_clip);
                for (int r = last_child + 1; r < count(); ++r) {
                    if (visualItemRect(item(r)).translated(0, trailing_offset).intersects(trailing_clip))
                        paint_item_row(painter, r, QPoint(0, trailing_offset), false);
                }
                painter.restore();
            }
            return;
        }

        if (m_animation_kind == AnimationKind::Collapse) {
            int const parent_row = clamp(m_anim_parent_row, 0, max(0, count() - 1));
            int const anchor_y = (parent_row < count()) ? (visualItemRect(item(parent_row)).bottom() + 1) : 0;
            int const remaining_h = qRound(m_anim_span * (1.0 - t));

            for (int r = 0; r <= parent_row && r < count(); ++r) {
                if (visualItemRect(item(r)).intersects(vp_rect))
                    paint_item_row(painter, r, {}, false);
            }

            if (remaining_h > 0 && !m_anim_pixmap.isNull()) {
                painter.save();
                painter.setClipRect(QRect(0, anchor_y, vp_w, remaining_h));
                painter.setOpacity(max(0.0, 1.0 - t * 1.2));
                int const drift_y = -qRound(FOLDER_REVEAL_DRIFT_PX * t);
                painter.drawPixmap(QPoint(0, anchor_y + drift_y), m_anim_pixmap);
                painter.restore();
            }

            int const trailing_top = anchor_y + remaining_h;
            if (trailing_top < vp_h) {
                QRect const trailing_clip(0, trailing_top, vp_w, vp_h - trailing_top);
                painter.save();
                painter.setClipRect(trailing_clip);
                for (int r = parent_row + 1; r < count(); ++r) {
                    if (visualItemRect(item(r)).translated(0, remaining_h).intersects(trailing_clip))
                        paint_item_row(painter, r, QPoint(0, remaining_h), false);
                }
                painter.restore();
            }
            return;
        }

        if (m_animation_kind == AnimationKind::RemoveRows) {
            int const first_trailing = clamp(m_anim_parent_row, 0, count());
            int anchor_y = m_anim_anchor_y;
            if (first_trailing < count())
                anchor_y = visualItemRect(item(first_trailing)).top();
            else if (count() > 0)
                anchor_y = visualItemRect(item(count() - 1)).bottom() + 1;
            int const remaining_h = qRound(m_anim_span * (1.0 - t));

            for (int r = 0; r < first_trailing; ++r) {
                if (visualItemRect(item(r)).intersects(vp_rect))
                    paint_item_row(painter, r, {}, false);
            }

            if (remaining_h > 0 && !m_anim_pixmap.isNull()) {
                painter.save();
                painter.setClipRect(QRect(0, anchor_y, vp_w, remaining_h));
                painter.setOpacity(max(0.0, 1.0 - t * 1.25));
                int const drift_y = -qRound(6.0 * t);
                painter.drawPixmap(QPoint(0, anchor_y + drift_y), m_anim_pixmap);
                painter.restore();
            }

            int const trailing_top = anchor_y + remaining_h;
            if (trailing_top < vp_h) {
                QRect const trailing_clip(0, trailing_top, vp_w, vp_h - trailing_top);
                painter.save();
                painter.setClipRect(trailing_clip);
                for (int r = first_trailing; r < count(); ++r) {
                    if (visualItemRect(item(r)).translated(0, remaining_h).intersects(trailing_clip))
                        paint_item_row(painter, r, QPoint(0, remaining_h), false);
                }
                painter.restore();
            }
            return;
        }

        if (m_animation_kind == AnimationKind::InsertRows) {
            int const first_row = clamp(m_anim_parent_row, 0, max(0, count() - 1));
            int const last_row = clamp(m_anim_last_child_row, first_row, max(0, count() - 1));
            int const anchor_y = (first_row < count()) ? visualItemRect(item(first_row)).top() : 0;
            int const revealed_h = qRound(m_anim_span * t);
            int const trailing_offset = revealed_h - m_anim_full_span;

            for (int r = 0; r < first_row; ++r) {
                if (visualItemRect(item(r)).intersects(vp_rect))
                    paint_item_row(painter, r, {}, false);
            }

            if (first_row < count() && revealed_h > 0) {
                QRect const reveal_clip(0, anchor_y, vp_w, revealed_h);
                painter.save();
                painter.setClipRect(reveal_clip);
                painter.setOpacity(min(1.0, t * 1.25));
                int const drift_y = -qRound(FOLDER_REVEAL_DRIFT_PX * (1.0 - t));
                for (int r = first_row; r <= last_row && r < count(); ++r) {
                    if (visualItemRect(item(r)).translated(0, drift_y).intersects(reveal_clip))
                        paint_item_row(painter, r, QPoint(0, drift_y), false);
                }
                painter.restore();
                if (is_pulsing())
                    paint_highlight_pulse(painter, reveal_clip, QPoint(0, drift_y));
            }

            int const trailing_top = anchor_y + revealed_h;
            if (trailing_top < vp_h) {
                QRect const trailing_clip(0, trailing_top, vp_w, vp_h - trailing_top);
                painter.save();
                painter.setClipRect(trailing_clip);
                for (int r = last_row + 1; r < count(); ++r) {
                    if (visualItemRect(item(r)).translated(0, trailing_offset).intersects(trailing_clip))
                        paint_item_row(painter, r, QPoint(0, trailing_offset), false);
                }
                painter.restore();
            }
            return;
        }

        if (m_animation_kind == AnimationKind::HorizontalSlide) {
            qreal const out_opacity = max(0.0, 1.0 - t * 1.45);
            if (!m_anim_pixmap.isNull() && out_opacity > 0.001) {
                painter.save();
                painter.setOpacity(out_opacity);
                painter.drawPixmap(QPointF(-m_anim_direction * SCOPE_LIST_SLIDE_PX * t, 0.0), m_anim_pixmap);
                painter.restore();
            }

            int const in_dx = qRound(m_anim_direction * SCOPE_LIST_SLIDE_PX * (1.0 - t));
            painter.save();
            painter.setOpacity(t);
            for (int r = 0; r < count(); ++r) {
                if (visualItemRect(item(r)).intersects(vp_rect))
                    paint_item_row(painter, r, QPoint(in_dx, 0), false);
            }
            painter.restore();
            return;
        }
    }

    QListWidget::paintEvent(event);
    if (is_pulsing()) {
        QPainter pulse_painter(viewport());
        paint_highlight_pulse(pulse_painter, viewport()->rect());
    }
    if (!m_has_drop_target)
        return;

    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    auto accent = m_colors.accent.isValid() ? m_colors.accent : palette().color(QPalette::Highlight);

    int gutter = m_pane == BlujayOverlayPane::Shelf ? LEFT_NUMBER_GUTTER_PX : DESK_LEFT_GUTTER_PX;

    if (m_drop_row >= 0 && m_drop_row < count()) {
        auto* target = item(m_drop_row);
        auto rect = visualItemRect(target);
        int depth = qMin(target->data(ROW_DEPTH_ROLE).toInt(), MAX_VISUAL_TREE_DEPTH);
        int left = rect.left() + gutter + depth * TREE_INDENT_PX;
        int right = rect.right() - 6;

        if (m_drop_zone == DropZone::Onto) {
            QRectF ring(left + 1.0, rect.top() + 2.5, max(16, right - left), rect.height() - 5.0);
            painter.setPen(QPen(accent, 2.0));
            painter.setBrush(blujay_with_alpha(accent, 0.14));
            painter.drawRoundedRect(ring, 9.0, 9.0);
        } else {
            qreal y = (m_drop_zone == DropZone::Above) ? (rect.top() + 1.0) : (rect.bottom() - 1.0);
            painter.setPen(QPen(accent, 2.0));
            painter.drawLine(QPointF(left + 6.0, y), QPointF(right, y));
            painter.setPen(Qt::NoPen);
            painter.setBrush(accent);
            painter.drawEllipse(QPointF(left + 3.0, y), 3.5, 3.5);
        }
    } else {
        // Dropping in empty space below the last item: draw indicator under the last item (or near top if empty).
        qreal y = 10.0;
        for (int i = count() - 1; i >= 0; --i) {
            auto* candidate = item(i);
            if (candidate->flags() & Qt::ItemIsSelectable) {
                y = visualItemRect(candidate).bottom() + 2.0;
                break;
            }
        }
        int left = gutter + 4;
        int right = viewport()->width() - 10;
        painter.setPen(QPen(accent, 2.0));
        painter.drawLine(QPointF(left + 6.0, y), QPointF(right, y));
        painter.setPen(Qt::NoPen);
        painter.setBrush(accent);
        painter.drawEllipse(QPointF(left + 3.0, y), 3.5, 3.5);
    }
}

void BlujayOverlayList::resizeEvent(QResizeEvent* event)
{
    if (m_animation_kind != AnimationKind::None) {
        bool const height_changed = event->size().height() != event->oldSize().height();
        if (height_changed || m_animation_kind == AnimationKind::HorizontalSlide)
            stop_animations();
    }
    QListWidget::resizeEvent(event);
}

void BlujayOverlayList::wheelEvent(QWheelEvent* event)
{
    if (m_animation_kind != AnimationKind::None)
        stop_animations();
    QListWidget::wheelEvent(event);
}

bool BlujayOverlayList::can_accept_mime(QMimeData const* mime) const
{
    if (!m_drag_drop_enabled || !mime)
        return false;
    if (m_pane == BlujayOverlayPane::Shelf)
        return mime->hasFormat(MIME_SHELF_ITEM) || mime->hasFormat(MIME_DESK_TAB) || mime->hasFormat(MIME_DESK_FOLDER);
    return mime->hasFormat(MIME_DESK_TAB) || mime->hasFormat(MIME_DESK_FOLDER);
}

void BlujayOverlayList::update_drop_target(QPoint pos, QMimeData const*)
{
    m_has_drop_target = true;
    auto* target = itemAt(pos);
    if (target && target->data(ROW_IS_HEADER_ROLE).toBool()) {
        // A section divider is only a gap between rows, so what's dropped on it goes next to the closest row.
        auto header_row = row(target);
        bool has_row_above = header_row > 0;
        if (auto* neighbor = item(has_row_above ? header_row - 1 : header_row + 1); neighbor && (neighbor->flags() & Qt::ItemIsSelectable)) {
            m_drop_row = row(neighbor);
            m_drop_zone = has_row_above ? DropZone::Below : DropZone::Above;
            viewport()->update();
            return;
        }
    }
    if (!target || !(target->flags() & Qt::ItemIsSelectable)) {
        m_drop_row = -1;
        m_drop_zone = DropZone::Below;
        viewport()->update();
        return;
    }

    m_drop_row = row(target);
    auto rect = visualItemRect(target);
    qreal rel_y = rect.height() > 0 ? static_cast<qreal>(pos.y() - rect.top()) / rect.height() : 0.5;
    auto target_kind = static_cast<BlujayOverlayRowKind>(target->data(ROW_KIND_ROLE).toInt());

    // Shelf folders, Desk folders, and Desk tabs accept "Onto" drops in the middle 50%.
    bool allows_onto = (m_pane == BlujayOverlayPane::Shelf && target_kind == BlujayOverlayRowKind::ShelfFolder)
        || (m_pane == BlujayOverlayPane::Desk && (target_kind == BlujayOverlayRowKind::OpenTab || target_kind == BlujayOverlayRowKind::DeskFolder));
    if (allows_onto) {
        if (rel_y < 0.25)
            m_drop_zone = DropZone::Above;
        else if (rel_y > 0.75)
            m_drop_zone = DropZone::Below;
        else
            m_drop_zone = DropZone::Onto;
    } else {
        m_drop_zone = rel_y < 0.5 ? DropZone::Above : DropZone::Below;
    }

    // Visually, the space directly below an expanded folder or parent tab sits above its first visible child,
    // so dropping there inserts inside that container rather than outside it.
    if (m_drop_zone == DropZone::Below && m_drop_row + 1 < count()) {
        auto* next = item(m_drop_row + 1);
        if (next && (next->flags() & Qt::ItemIsSelectable)
            && next->data(ROW_DEPTH_ROLE).toInt() > target->data(ROW_DEPTH_ROLE).toInt()) {
            m_drop_row = m_drop_row + 1;
            m_drop_zone = DropZone::Above;
        }
    }
    viewport()->update();
}

void BlujayOverlayList::clear_drop_indicator()
{
    if (!m_has_drop_target)
        return;
    m_has_drop_target = false;
    m_drop_row = -1;
    viewport()->update();
}

}
