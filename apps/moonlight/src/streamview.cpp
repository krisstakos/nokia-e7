#include "streamview.h"
#include "session.h"
#include "gamepadoverlay.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QStringList>
#include <QTouchEvent>

extern "C" {
#include <Limelight.h>
}

StreamView::StreamView(QWidget *parent)
    : QWidget(parent), m_session(0), m_pad(new GamepadOverlay(this)), m_streamW(640), m_streamH(360),
      m_videoShown(false), m_editing(false), m_menuOpen(false), m_sawTouch(false), m_mouseTouch(-2)
{
    setAttribute(Qt::WA_AcceptTouchEvents);
    connect(m_pad, SIGNAL(stateChanged()), this, SLOT(padStateChanged()));
    connect(m_pad, SIGNAL(menuRequested()), this, SLOT(openMenu()));
    connect(m_pad, SIGNAL(changed()), this, SLOT(update()));
    setAttribute(Qt::WA_LockLandscapeOrientation);
    // Opaque until the video surface is attached (setVideoShown): an alpha
    // window is only needed to see the surface behind it, and opaque windows
    // also work where translucent ones are not drawn (EKA2L1).
    setAttribute(Qt::WA_NoSystemBackground);
    setAutoFillBackground(false);
    setFocusPolicy(Qt::StrongFocus);
}

void StreamView::attachTo(QWidget *host)
{
    setParent(host);
    host->installEventFilter(this);
    setGeometry(host->rect());
    hide();
}

// The stream is always landscape. If the window itself is portrait (the
// UI is rotated inside it, as Symbian Components do for a locked landscape
// page when the screen stays portrait), draw rotated and map touches back.
bool StreamView::rotated() const
{
    return height() > width();
}

QSize StreamView::logicalSize() const
{
    return rotated() ? QSize(height(), width()) : size();
}

QPointF StreamView::toLogical(const QPointF &p) const
{
    // inverse of paintEvent's translate(width, 0) + rotate(90)
    return rotated() ? QPointF(p.y(), width() - p.x()) : p;
}

void StreamView::makeNative()
{
    if (testAttribute(Qt::WA_NativeWindow))
        return;
    setAttribute(Qt::WA_NativeWindow);
    winId();
}

void StreamView::present()
{
    if (parentWidget())
        setGeometry(parentWidget()->rect());
    show();
    raise();
    activateWindow();
    setFocus();
}

bool StreamView::eventFilter(QObject *o, QEvent *e)
{
    if (o == parentWidget() && e->type() == QEvent::Resize)
        setGeometry(parentWidget()->rect());
    return false;
}

void StreamView::setVideoShown(bool shown)
{
    m_videoShown = shown;
    setAttribute(Qt::WA_TranslucentBackground, shown);   // Qt/S60 switches the RWindow's alpha channel
    update();
}

void StreamView::setOverlay(const QString &text)
{
    m_overlay = text;
    update();
}

void StreamView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    // Transparent everywhere: the video surface is the window background.
    // Black until it is there (otherwise the menu would show through).
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(rect(), m_videoShown ? QColor(Qt::transparent) : QColor(Qt::black));
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    if (rotated()) {
        p.translate(width(), 0);
        p.rotate(90);
    }
    const QSize ls = logicalSize();
    m_pad->paint(p, ls, m_editing);
    if (m_menuOpen) {
        p.fillRect(QRect(QPoint(0, 0), ls), QColor(0, 0, 0, 150));
        QList<QRectF> rs = menuRects();
        QStringList items = menuItems();
        QFont mf = font();
        mf.setPixelSize(18);
        mf.setBold(true);
        p.setFont(mf);
        for (int i = 0; i < rs.size(); i++) {
            p.setPen(QColor(255, 255, 255, 230));
            p.setBrush(i == 1 ? QColor(160, 40, 40, 235) : QColor(40, 44, 50, 235));
            p.drawRoundedRect(rs[i], 8, 8);
            p.drawText(rs[i], Qt::AlignCenter, items[i]);
        }
    }
    if (m_overlay.isEmpty() || m_editing)
        return;
    QFont f = font();
    f.setPixelSize(14);
    p.setFont(f);
    QRect r(4, 4, ls.width() - 8, 60);
    p.setPen(QColor(0, 0, 0, 200));
    p.drawText(r.translated(1, 1), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, m_overlay);
    p.setPen(QColor(255, 255, 255, 230));
    p.drawText(r, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, m_overlay);
}

void StreamView::movePointer(const QPoint &pos)
{
    if (!m_session)
        return;
    const QSize ls = logicalSize();
    int x = qBound(0, pos.x() * m_streamW / qMax(1, ls.width()), m_streamW - 1);
    int y = qBound(0, pos.y() * m_streamH / qMax(1, ls.height()), m_streamH - 1);
    m_session->mouseMoveAbs(x, y, m_streamW, m_streamH);
}

// ---- pointer routing ----------------------------------------------------
// Each finger either holds a gamepad control or, when it lands outside them,
// drives the PC's mouse (one finger at a time; tap = left click).

void StreamView::pointerDown(int id, const QPointF &windowPos)
{
    const QPointF pos = toLogical(windowPos);
    if (m_menuOpen) {
        QList<QRectF> rs = menuRects();
        int hitItem = -1;
        for (int i = 0; i < rs.size(); i++)
            if (rs[i].contains(pos))
                hitItem = i;
        closeMenu();
        switch (hitItem) {
        case 0: emit exitRequested(); break;
        case 1: emit quitRequested(); break;
        case 2: editControls(); break;
        case 3: m_pad->setEnabled(!m_pad->enabled()); break;
        default: break;   // Back / outside
        }
        return;
    }
    if (m_editing) {
        if (m_pad->editDown(pos, logicalSize())) {
            m_editing = false;
            update();
            emit editFinished();
        }
        return;
    }
    if (m_pad->touchDown(id, pos, logicalSize()))
        return;
    if (m_mouseTouch == -2 && m_session) {
        m_mouseTouch = id;
        movePointer(pos.toPoint());
        m_session->mouseButton(true, BUTTON_LEFT);
    }
}

void StreamView::pointerMove(int id, const QPointF &windowPos)
{
    const QPointF pos = toLogical(windowPos);
    if (m_menuOpen)
        return;
    if (m_editing) {
        m_pad->editMove(pos, logicalSize());
        return;
    }
    if (id == m_mouseTouch) {
        movePointer(pos.toPoint());
        return;
    }
    m_pad->touchMove(id, pos, logicalSize());
}

void StreamView::pointerUp(int id, const QPointF &windowPos)
{
    const QPointF pos = toLogical(windowPos);
    if (m_editing) {
        m_pad->editUp();
        return;
    }
    if (id == m_mouseTouch) {
        m_mouseTouch = -2;
        movePointer(pos.toPoint());
        if (m_session)
            m_session->mouseButton(false, BUTTON_LEFT);
        return;
    }
    m_pad->touchUp(id);
}

bool StreamView::event(QEvent *e)
{
    switch (e->type()) {
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd: {
        m_sawTouch = true;
        QTouchEvent *te = static_cast<QTouchEvent *>(e);
        foreach (const QTouchEvent::TouchPoint &tp, te->touchPoints()) {
            switch (tp.state()) {
            case Qt::TouchPointPressed: pointerDown(tp.id(), tp.pos()); break;
            case Qt::TouchPointMoved: pointerMove(tp.id(), tp.pos()); break;
            case Qt::TouchPointReleased: pointerUp(tp.id(), tp.pos()); break;
            default: break;
            }
        }
        e->accept();
        return true;
    }
    default:
        return QWidget::event(e);
    }
}

// Platforms (or the emulator) that only deliver mouse events: one pointer.
void StreamView::mousePressEvent(QMouseEvent *e)
{
    if (!m_sawTouch)
        pointerDown(-1, e->posF());
}

void StreamView::mouseMoveEvent(QMouseEvent *e)
{
    if (!m_sawTouch)
        pointerMove(-1, e->posF());
}

void StreamView::mouseReleaseEvent(QMouseEvent *e)
{
    if (!m_sawTouch)
        pointerUp(-1, e->posF());
}

void StreamView::padStateChanged()
{
    if (!m_session)
        return;
    PadState st = m_pad->state();
    m_session->gamepad(st.buttons, st.lt, st.rt, st.lx, st.ly, st.rx, st.ry);
}

// ---- stream menu (the gamepad's \u2630 button) ---------------------------

QStringList StreamView::menuItems() const
{
    return QStringList() << "Disconnect" << "Quit game" << "Edit controls"
                         << (m_pad->enabled() ? "Hide controls" : "Show controls") << "Back";
}

QList<QRectF> StreamView::menuRects() const
{
    QList<QRectF> l;
    const int n = 5, h = 46, gap = 8, w = 260;
    const QSize ls = logicalSize();
    double top = (ls.height() - (n * h + (n - 1) * gap)) / 2.0;
    for (int i = 0; i < n; i++)
        l << QRectF((ls.width() - w) / 2.0, top + i * (h + gap), w, h);
    return l;
}

void StreamView::openMenu()
{
    m_pad->releaseAll();
    m_menuOpen = true;
    update();
}

void StreamView::closeMenu()
{
    m_menuOpen = false;
    update();
}

void StreamView::editControls()
{
    m_pad->releaseAll();
    m_menuOpen = false;
    m_editing = true;
    present();
    update();
}

// Qt key -> Windows virtual-key code, which is what GameStream expects.
static int toVk(int key)
{
    if (key >= Qt::Key_A && key <= Qt::Key_Z)
        return 0x41 + (key - Qt::Key_A);
    if (key >= Qt::Key_0 && key <= Qt::Key_9)
        return 0x30 + (key - Qt::Key_0);
    switch (key) {
    case Qt::Key_Space: return 0x20;
    case Qt::Key_Return: case Qt::Key_Enter: case Qt::Key_Select: return 0x0D;
    case Qt::Key_Backspace: return 0x08;
    case Qt::Key_Tab: return 0x09;
    case Qt::Key_Escape: return 0x1B;
    case Qt::Key_Left: return 0x25;
    case Qt::Key_Up: return 0x26;
    case Qt::Key_Right: return 0x27;
    case Qt::Key_Down: return 0x28;
    case Qt::Key_Shift: return 0xA0;
    case Qt::Key_Control: return 0xA2;
    case Qt::Key_Alt: return 0xA4;
    case Qt::Key_Comma: return 0xBC;
    case Qt::Key_Period: return 0xBE;
    case Qt::Key_Minus: return 0xBD;
    case Qt::Key_Slash: case Qt::Key_Question: return 0xBF;
    case Qt::Key_Semicolon: case Qt::Key_Colon: return 0xBA;
    case Qt::Key_Apostrophe: case Qt::Key_QuoteDbl: return 0xDE;
    case Qt::Key_Equal: case Qt::Key_Plus: return 0xBB;
    case Qt::Key_At: return 0x32;
    case Qt::Key_Delete: return 0x2E;
    default: return 0;
    }
}

void StreamView::sendKey(QKeyEvent *e, bool down)
{
    if (e->isAutoRepeat() || !m_session)
        return;
    int vk = toVk(e->key());
    if (!vk)
        return;
    int mods = 0;
    Qt::KeyboardModifiers m = e->modifiers();
    if (m & Qt::ShiftModifier) mods |= MODIFIER_SHIFT;
    if (m & Qt::ControlModifier) mods |= MODIFIER_CTRL;
    if (m & Qt::AltModifier) mods |= MODIFIER_ALT;
    m_session->key(vk, down, mods);
}

void StreamView::keyPressEvent(QKeyEvent *e)
{
    // Ctrl+Backspace leaves the stream (the game keeps running on the PC).
    if (e->key() == Qt::Key_Backspace && (e->modifiers() & Qt::ControlModifier)) {
        emit exitRequested();
        return;
    }
    // Ctrl+M (or the phone's menu key) opens the stream menu.
    if ((e->key() == Qt::Key_M && (e->modifiers() & Qt::ControlModifier)) || e->key() == Qt::Key_Menu) {
        m_menuOpen ? closeMenu() : openMenu();
        return;
    }
    sendKey(e, true);
}

void StreamView::keyReleaseEvent(QKeyEvent *e)
{
    sendKey(e, false);
}
