/*
 * Blujay: always-visible floating indicator over the page while any tab shares a screen or window.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/Platform.h>
#include <AK/kmalloc.h>
#if defined(AK_OS_MACOS)
#    include <UI/Qt/MacWindow.h>
#endif

#include <QPointer>
#include <QString>
#include <QWidget>

class QPushButton;

namespace Ladybird {

class BrowserWindow;
class Tab;

// Compact floating pill shown at the top-center of a window over the page while any tab shares a screen or window.
// Hides automatically while the Blujay overlay is open (where the Desk row shows the sharing status instead).
class BlujayScreenSharingPill final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit BlujayScreenSharingPill(BrowserWindow&);
    virtual ~BlujayScreenSharingPill() override;

    Function<void()> on_activate;
    Function<void()> on_stop;

    void update_state(QString const& label, QString const& stop_label, bool can_switch_to_tab, QString const& tooltip);
    void show_over(Tab* current_tab);
    void hide_pill();
    void reposition();

protected:
    virtual void paintEvent(QPaintEvent*) override;
    virtual void mousePressEvent(QMouseEvent*) override;
    virtual void mouseReleaseEvent(QMouseEvent*) override;
    virtual void mouseMoveEvent(QMouseEvent*) override;
    virtual void leaveEvent(QEvent*) override;
#if defined(AK_OS_MACOS)
    virtual void hideEvent(QHideEvent*) override;
    virtual void moveEvent(QMoveEvent*) override;
    virtual void resizeEvent(QResizeEvent*) override;
#endif

private:
    QRect label_hit_rect() const;
    void relayout();
#if defined(AK_OS_MACOS)
    void update_appkit_chrome();
#endif

    BrowserWindow& m_window;
    QPointer<Tab> m_attached_tab;
    QPushButton* m_stop_button { nullptr };
    QString m_label;
    QString m_elided_label;
    bool m_can_switch_to_tab { false };
    bool m_label_hovered { false };
    bool m_label_pressed { false };
#if defined(AK_OS_MACOS)
    AppKitViewShadow m_appkit_shadow;
#endif
};

}
