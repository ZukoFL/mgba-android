/* Touch interface for the Qt version of mGBA, see TouchUi.h.
 *
 * Adapted from the touch interface of Snes9x and FCEUX for Android by the same author
 * (https://github.com/ZukoFL/snes9x-android, https://github.com/ZukoFL/fceux-android).
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "TouchUi.h"

#include "Action.h"
#include "ConfigController.h"
#include "CoreController.h"
#include "Display.h"
#include "LoadSaveState.h"
#include "Window.h"

#include <cmath>
#include <functional>
#include <map>
#include <vector>

#include <QAbstractItemView>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLocale>
#include <QMainWindow>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProgressDialog>
#include <QProxyStyle>
#include <QScreen>
#include <QScrollArea>
#include <QScroller>
#include <QStandardPaths>
#include <QStyleOption>
#include <QTimer>
#include <QTouchEvent>
#include <QVBoxLayout>

#include <mgba/internal/gba/input.h>

#ifdef __ANDROID__
#include <android/log.h>
#include <pthread.h>
#include <unistd.h>
#endif

using namespace QGBA;

// Runs a key through the shortcuts. Exported by QtGui for QtTest.
QT_BEGIN_NAMESPACE
Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(QObject *o, ulong timestamp, int k,
	Qt::KeyboardModifiers mods, const QString &text = QString(), bool autorep = false, ushort count = 1);
QT_END_NAMESPACE

namespace
{

const QColor BG_COLOR(24, 24, 27);
const QColor KEY_COLOR(58, 58, 64);
const QColor KEY_DOWN_COLOR(120, 120, 132);
const QColor TEXT_COLOR(232, 232, 236);
const QColor ON_COLOR(255, 206, 64);
const QColor TITLE_COLOR(44, 62, 92);

const int DEFAULT_SCALE = 80;

// One bit for each key of the console, as the core numbers them
enum PadBit
{
	PAD_A      = 1 << GBA_KEY_A,
	PAD_B      = 1 << GBA_KEY_B,
	PAD_SELECT = 1 << GBA_KEY_SELECT,
	PAD_START  = 1 << GBA_KEY_START,
	PAD_RIGHT  = 1 << GBA_KEY_RIGHT,
	PAD_LEFT   = 1 << GBA_KEY_LEFT,
	PAD_UP     = 1 << GBA_KEY_UP,
	PAD_DOWN   = 1 << GBA_KEY_DOWN,
	PAD_R      = 1 << GBA_KEY_R,
	PAD_L      = 1 << GBA_KEY_L
};

// The desktop look with everything that is tapped made big enough for a finger
class TouchStyle : public QProxyStyle
{
	public:
		TouchStyle(void) : QProxyStyle(QStringLiteral("fusion")) {}

		int pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const override
		{
			switch (metric)
			{
				case PM_ScrollBarExtent:             return 24;
				case PM_IndicatorWidth:
				case PM_IndicatorHeight:
				case PM_ExclusiveIndicatorWidth:
				case PM_ExclusiveIndicatorHeight:    return 20;
				case PM_SliderThickness:
				case PM_SliderControlThickness:      return 28;
				default: return QProxyStyle::pixelMetric(metric, option, widget);
			}
		}

		QSize sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &contents,
			const QWidget *widget) const override
		{
			QSize size = QProxyStyle::sizeFromContents(type, option, contents, widget);

			switch (type)
			{
				case CT_MenuItem:
				{
					const QStyleOptionMenuItem *item = qstyleoption_cast<const QStyleOptionMenuItem*>(option);
					if (!item || (item->menuItemType != QStyleOptionMenuItem::Separator)) { size.setHeight(qMax(size.height(), 36)); }
				}
				break;
				case CT_MenuBarItem:  size = QSize(size.width() + 10, qMax(size.height(), 34)); break;
				case CT_ComboBox:
				case CT_SpinBox:
				case CT_PushButton:
				case CT_ToolButton:
				case CT_LineEdit:     size.setHeight(qMax(size.height(), 32)); break;
				case CT_ItemViewItem: size.setHeight(qMax(size.height(), 32)); break;
				default: break;
			}
			return size;
		}
};
QPointer<QGBA::Window> s_window;
QPointer<QWidget> s_consoleArea;

QString pickText(const char *en, const char *uk)
{
	static const bool ukrainian = QLocale::system().language() == QLocale::Ukrainian;
	return QString::fromUtf8(ukrainian ? uk : en);
}

//----------------------------------------------------------------------------
// Shared by the pad and the keyboard: delivers touches, or the mouse when there
// is no touch screen, as numbered points that go down, move and go up.
//----------------------------------------------------------------------------
class TouchSurface : public QWidget
{
	public:
		TouchSurface(QWidget *parent) : QWidget(parent)
		{
			setAttribute(Qt::WA_AcceptTouchEvents);
			setAttribute(Qt::WA_OpaquePaintEvent);
			setFocusPolicy(Qt::NoFocus);
		}

	protected:
		virtual void pointDown(int id, const QPointF &pos) = 0;
		virtual void pointMove(int id, const QPointF &pos) = 0;
		virtual void pointUp(int id, const QPointF &pos) = 0;
		virtual void pointsCancelled(void) = 0;

		bool event(QEvent *event) override
		{
			switch (event->type())
			{
				case QEvent::TouchBegin:
				case QEvent::TouchUpdate:
				case QEvent::TouchEnd:
				{
					QTouchEvent *te = static_cast<QTouchEvent*>(event);

					for (const QEventPoint &p : te->points())
					{
						switch (p.state())
						{
							case QEventPoint::Pressed:  pointDown(p.id(), p.position()); break;
							case QEventPoint::Updated:  pointMove(p.id(), p.position()); break;
							case QEventPoint::Released: pointUp(p.id(), p.position());   break;
							default: break;
						}
					}
					event->accept();
					return true;
				}
				case QEvent::TouchCancel:
				case QEvent::Hide:
				case QEvent::WindowDeactivate:
					pointsCancelled();
				break;
				default:
				break;
			}
			return QWidget::event(event);
		}
		void mousePressEvent(QMouseEvent *event) override
		{
			if (event->button() == Qt::LeftButton)
			{
				pointDown(-1, event->position());
			}
			event->accept();
		}
		void mouseDoubleClickEvent(QMouseEvent *event) override { mousePressEvent(event); }
		void mouseMoveEvent(QMouseEvent *event) override
		{
			if (event->buttons() & Qt::LeftButton)
			{
				pointMove(-1, event->position());
			}
			event->accept();
		}
		void mouseReleaseEvent(QMouseEvent *event) override
		{
			if (event->button() == Qt::LeftButton)
			{
				pointUp(-1, event->position());
			}
			event->accept();
		}
		// Long presses arrive as right clicks, which mean nothing here
		void contextMenuEvent(QContextMenuEvent *event) override { event->accept(); }
};

//----------------------------------------------------------------------------
// On-screen PC keyboard. Keys go to whatever has the focus in its window.
//----------------------------------------------------------------------------
class TouchKeyboard : public TouchSurface
{
	public:
		TouchKeyboard(QWidget *parent) : TouchSurface(parent)
		{
			setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
			repeatTimer.setParent(this);
			QObject::connect(&repeatTimer, &QTimer::timeout, this, [this]() { repeatKey(); });
			buildKeys();
		}

		QSize sizeHint(void) const override { return QSize(320, 6 * 34); }
		QSize minimumSizeHint(void) const override { return QSize(200, 6 * 26); }

	protected:
		struct Key
		{
			QString label;
			QString shifted;   // empty: same key without text
			int     code;
			int     shiftCode;
			float   width;
			QRectF  rect;
		};
		enum { KEY_FN = -1 };

		void buildKeys(void)
		{
			auto k = [](const char *l, int code, float w = 1.0f)
			{
				return Key{ QString::fromUtf8(l), QString(), code, code, w, QRectF() };
			};
			auto t = [](const char *l, const char *s, int code, int shiftCode)
			{
				return Key{ QString::fromUtf8(l), QString::fromUtf8(s), code, shiftCode, 1.0f, QRectF() };
			};
			auto letters = [&t](const char *s)
			{
				std::vector<Key> row;
				for (; *s; s++)
				{
					const char lower[2] = { (char)(*s + 32), 0 };
					const char upper[2] = { *s, 0 };
					row.push_back(t(lower, upper, *s, *s));
				}
				return row;
			};
			rows.clear();
			rows.push_back({ k("Esc", Qt::Key_Escape), k("Tab", Qt::Key_Tab), k("Ctrl", Qt::Key_Control),
				k("Shift", Qt::Key_Shift), k("Alt", Qt::Key_Alt), k("Fn", KEY_FN),
				k("Home", Qt::Key_Home), k("End", Qt::Key_End), k("PgUp", Qt::Key_PageUp), k("PgDn", Qt::Key_PageDown) });
			if (fnActive)
			{
				rows.push_back({ k("F1", Qt::Key_F1), k("F2", Qt::Key_F2), k("F3", Qt::Key_F3), k("F4", Qt::Key_F4),
					k("F5", Qt::Key_F5), k("F6", Qt::Key_F6), k("F7", Qt::Key_F7), k("F8", Qt::Key_F8),
					k("F9", Qt::Key_F9), k("F10", Qt::Key_F10) });
				rows.push_back({ k("F11", Qt::Key_F11), k("F12", Qt::Key_F12), k("Ins", Qt::Key_Insert),
					k("Pause", Qt::Key_Pause), t("`", "~", Qt::Key_QuoteLeft, Qt::Key_AsciiTilde),
					t("[", "{", Qt::Key_BracketLeft, Qt::Key_BraceLeft), t("]", "}", Qt::Key_BracketRight, Qt::Key_BraceRight),
					t("\\", "|", Qt::Key_Backslash, Qt::Key_Bar) });
			}
			else
			{
				rows.push_back({ t("1", "!", Qt::Key_1, Qt::Key_Exclam), t("2", "@", Qt::Key_2, Qt::Key_At),
					t("3", "#", Qt::Key_3, Qt::Key_NumberSign), t("4", "$", Qt::Key_4, Qt::Key_Dollar),
					t("5", "%", Qt::Key_5, Qt::Key_Percent), t("6", "^", Qt::Key_6, Qt::Key_AsciiCircum),
					t("7", "&", Qt::Key_7, Qt::Key_Ampersand), t("8", "*", Qt::Key_8, Qt::Key_Asterisk),
					t("9", "(", Qt::Key_9, Qt::Key_ParenLeft), t("0", ")", Qt::Key_0, Qt::Key_ParenRight) });
				rows.push_back(letters("QWERTYUIOP"));
			}
			std::vector<Key> row = letters("ASDFGHJKL");
			row.push_back(k("Bksp", Qt::Key_Backspace));
			rows.push_back(row);
			row = letters("ZXCVBNM");
			row.push_back(t(",", "<", Qt::Key_Comma, Qt::Key_Less));
			row.push_back(t(".", ">", Qt::Key_Period, Qt::Key_Greater));
			row.push_back(t("/", "?", Qt::Key_Slash, Qt::Key_Question));
			rows.push_back(row);
			rows.push_back({ t("-", "_", Qt::Key_Minus, Qt::Key_Underscore), t("=", "+", Qt::Key_Equal, Qt::Key_Plus),
				t(";", ":", Qt::Key_Semicolon, Qt::Key_Colon), k("Space", Qt::Key_Space, 1.6f),
				k("Del", Qt::Key_Delete), k("Enter", Qt::Key_Return, 1.4f),
				k("\xE2\x86\x90", Qt::Key_Left), k("\xE2\x86\x91", Qt::Key_Up),
				k("\xE2\x86\x93", Qt::Key_Down), k("\xE2\x86\x92", Qt::Key_Right) });
			layoutKeys();
		}

		void layoutKeys(void)
		{
			const qreal rowH = (qreal)height() / rows.size();
			qreal y = 0;

			for (auto &row : rows)
			{
				float total = 0;
				for (const Key &key : row) { total += key.width; }
				qreal x = 0;
				for (Key &key : row)
				{
					const qreal w = width() * key.width / total;
					key.rect = QRectF(x, y, w, rowH);
					x += w;
				}
				y += rowH;
			}
			update();
		}

		void resizeEvent(QResizeEvent *) override { layoutKeys(); }

		static Qt::KeyboardModifier modifierOf(int code)
		{
			switch (code)
			{
				case Qt::Key_Control: return Qt::ControlModifier;
				case Qt::Key_Shift:   return Qt::ShiftModifier;
				case Qt::Key_Alt:     return Qt::AltModifier;
				default:              return Qt::NoModifier;
			}
		}

		void paintEvent(QPaintEvent *) override
		{
			QPainter p(this);
			p.fillRect(rect(), BG_COLOR);
			p.setRenderHint(QPainter::Antialiasing);
			const bool shift = mods & Qt::ShiftModifier;

			for (const auto &row : rows)
			{
				for (const Key &key : row)
				{
					bool down = (key.code == KEY_FN) ? fnActive : (bool)(mods & modifierOf(key.code));

					for (const auto &h : held) { down = down || (h.second.code == key.code); }

					p.setPen(Qt::NoPen);
					p.setBrush(down ? KEY_DOWN_COLOR : KEY_COLOR);
					p.drawRoundedRect(key.rect.adjusted(1.5, 1.5, -1.5, -1.5), 4, 4);

					QString label = (shift && !key.shifted.isEmpty()) ? key.shifted : key.label;
					QFont f = font();
					int px = (int)(key.rect.height() * 0.45);
					f.setPixelSize(qBound(8, px, 22));
					while ((f.pixelSize() > 8) && (QFontMetrics(f).horizontalAdvance(label) > key.rect.width() - 5))
					{
						f.setPixelSize(f.pixelSize() - 1);
					}
					p.setFont(f);
					p.setPen(TEXT_COLOR);
					p.drawText(key.rect, Qt::AlignCenter, label);
				}
			}
		}

		const Key *keyAt(const QPointF &pos) const
		{
			for (const auto &row : rows)
			{
				for (const Key &key : row)
				{
					if (key.rect.contains(pos)) { return &key; }
				}
			}
			return nullptr;
		}

		QWidget *target(void) const
		{
			if (QWidget *popup = QApplication::activePopupWidget()) { return popup; }
			QWidget *w = window()->focusWidget();
			return w ? w : window();
		}

		void send(QEvent::Type type, int code, const QString &text, bool repeat = false)
		{
			QPointer<QWidget> w = target();

			if (type == QEvent::KeyPress)
			{
				if (qt_sendShortcutOverrideEvent(w, 0, code, mods, text, repeat))
				{
					return;
				}
				if (!w) { return; }
			}
			QKeyEvent ev(type, code, mods, text, repeat);
			QApplication::sendEvent(w, &ev);
		}

		void pointDown(int id, const QPointF &pos) override
		{
			const Key *key = keyAt(pos);

			if (key == nullptr) { return; }

			if (key->code == KEY_FN)
			{
				fnActive = !fnActive;
				buildKeys();
				return;
			}
			const Qt::KeyboardModifier mod = modifierOf(key->code);

			if (mod != Qt::NoModifier)
			{	// Sticky: stays on until it has been used, or is tapped again
				const int code = key->code;
				const bool on = !(mods & mod);
				mods.setFlag(mod, on);
				send(on ? QEvent::KeyPress : QEvent::KeyRelease, code, QString());
				update();
				return;
			}
			Held h;
			const bool shift = mods & Qt::ShiftModifier;
			h.code = key->code;
			h.sent = shift ? key->shiftCode : key->code;
			if (!key->shifted.isEmpty() && !(mods & (Qt::ControlModifier | Qt::AltModifier)))
			{
				h.text = shift ? key->shifted : key->label;
			}
			else if (key->code == Qt::Key_Space)
			{
				h.text = QStringLiteral(" ");
			}
			held[id] = h;
			update();

			// Games and hotkeys want to know how long a key is held, text wants repeats
			if (qobject_cast<QGBA::Window*>(window()) == nullptr)
			{
				repeatTimer.start(450);
			}
			// May open a dialog and not return for a while
			send(QEvent::KeyPress, h.sent, h.text);
		}
		void pointMove(int, const QPointF &) override {}
		void pointUp(int id, const QPointF &) override
		{
			auto it = held.find(id);

			if (it == held.end()) { return; }

			const Held h = it->second;
			held.erase(it);
			repeatTimer.stop();
			send(QEvent::KeyRelease, h.sent, h.text);
			releaseModifiers();
			update();
		}
		void pointsCancelled(void) override
		{
			repeatTimer.stop();
			std::map<int, Held> old;
			old.swap(held);
			for (const auto &h : old)
			{
				send(QEvent::KeyRelease, h.second.sent, h.second.text);
			}
			releaseModifiers();
			update();
		}
		void releaseModifiers(void)
		{
			for (int code : { (int)Qt::Key_Control, (int)Qt::Key_Shift, (int)Qt::Key_Alt })
			{
				if (mods & modifierOf(code))
				{
					mods.setFlag(modifierOf(code), false);
					send(QEvent::KeyRelease, code, QString());
				}
			}
		}
		void repeatKey(void)
		{
			if (held.empty())
			{
				repeatTimer.stop();
				return;
			}
			repeatTimer.start(60);
			const Held h = held.rbegin()->second;
			send(QEvent::KeyPress, h.sent, h.text, true);
		}

	private:
		struct Held
		{
			int code = 0;
			int sent = 0;
			QString text;
		};
		std::vector<std::vector<Key>> rows;
		std::map<int, Held>  held;
		Qt::KeyboardModifiers mods = Qt::NoModifier;
		QTimer repeatTimer;
		bool fnActive = false;
};

//----------------------------------------------------------------------------
// The picture, or what the main window shows in its place, and the touch
// controls around it.
//----------------------------------------------------------------------------
class TouchConsoleArea : public TouchSurface
{
	public:
		enum Tool
		{
			TOOL_NONE = -1,
			TOOL_MENU,
			TOOL_OPEN,
			TOOL_PAUSE,
			TOOL_TURBO,
			TOOL_REWIND, // only when it is enabled in the settings
			TOOL_SAVE,
			TOOL_LOAD,
			TOOL_KEYBOARD,
			TOOL_PAD,
			TOOL_FULLSCREEN,
			TOOL_COUNT
		};

		TouchConsoleArea(QGBA::Window *w) : TouchSurface(w), win(w)
		{
			keyboard = new TouchKeyboard(this);
			keyboard->hide();
			padVisible = win->config()->getOption("touchPad", 1).toInt();
			setMinimumSize(200, 200);

			// What is shown here can also change from the menus and the settings
			QTimer *t = new QTimer(this);
			QObject::connect(t, &QTimer::timeout, this, [this]() { refresh(); });
			t->start(250);
		}

		void setViewport(QWidget *view)
		{
			if (view == viewport) { return; }

			if (viewport && (viewport->parentWidget() == this))
			{	// It still belongs to the main window, which may show it again
				viewport->hide();
				viewport->setParent(nullptr);
			}
			viewport = view;
			passive  = qobject_cast<QGBA::Display*>(view) || qobject_cast<WindowBackground*>(view);
			view->setParent(this);
			// The list of games and the save states are used with the finger, the picture is not
			view->setAttribute(Qt::WA_TransparentForMouseEvents, passive);
			view->show();
			releaseAll();
			arrange();
		}

		bool isPadVisible(void) const { return padVisible; }

		void setPadVisible(bool visible)
		{
			padVisible = visible;
			win->config()->setOption("touchPad", visible);
			releaseAll();
			arrange();
		}

		void releaseAll(void)
		{
			points.clear();
			publish();
		}

	protected:
		struct Round { QPointF c; qreal r = 0; };

		void resizeEvent(QResizeEvent *) override { arrange(); }

		bool event(QEvent *event) override
		{
			// A touch that the list of games or the page of save states has no use for comes here
			// next. Refused here too, it goes back to them as a click of the mouse.
			if ((event->type() == QEvent::TouchBegin) && !passive && viewport)
			{
				for (const QEventPoint &p : static_cast<QTouchEvent*>(event)->points())
				{
					if (viewport->geometry().contains(p.position().toPoint()))
					{
						event->ignore();
						return false;
					}
				}
			}
			return TouchSurface::event(event);
		}

		bool isActive(const char *name) const
		{
			auto action = win->action(name);
			return action && action->isActive();
		}

		void refresh(void)
		{
			const bool paused = win->controller() && isActive("pause");
			const bool turbo  = win->controller() && isActive("fastForward");

			if ((paused != shownPaused) || (turbo != shownTurbo))
			{
				shownPaused = paused;
				shownTurbo  = turbo;
				update();
			}
			if ((toolList() != tools) || (videoAspect() != shownAspect))
			{
				releaseAll();
				arrange();
			}
		}

		std::vector<int> toolList(void) const
		{
			const bool rewind = win->config()->getOption("rewindEnable").toInt();
			std::vector<int> list;
			for (int i = 0; i < TOOL_COUNT; i++)
			{
				if ((i != TOOL_REWIND) || rewind) { list.push_back(i); }
			}
			return list;
		}

		// Width / height the picture wants to have
		qreal videoAspect(void) const
		{
			const QSize size = win->controller() ? win->contentSize(true) : QSize();
			return size.isEmpty() ? 1.5 : (qreal)size.width() / size.height();
		}

		void arrange(void)
		{
			if ((viewport == nullptr) || (keyboard == nullptr)) { return; }

			const qreal aspect = videoAspect();
			const qreal W = width(), H = height();
			const bool keys = !keyboard->isHidden();

			shownAspect = aspect;
			tools     = toolList();
			landscape = W > H * 1.05;
			const bool wantPad = padVisible && passive;
			showPad   = wantPad && !(keys && !landscape);

			const int count = (int)tools.size();
			const int half  = (count + 1) / 2;

			for (QRectF &r : toolRect) { r = QRectF(); }

			QRectF video, leftZone, rightZone;

			if (landscape)
			{
				const qreal kh = keys ? qMin(H * 0.5, 230.0) : 0;
				const qreal vh = H - kh;
				const qreal minSide = wantPad ? qMin(170.0, W * 0.27) : 46.0;
				const qreal side = wantPad ? qMax(qMin((W - vh * aspect) / 2, W * 0.32), minSide) : minSide;

				video = QRectF(side, 0, W - 2 * side, vh);

				if (wantPad)
				{
					const qreal b = qMin(46.0, side / half);
					for (int i = 0; i < half; i++)     { toolRect[tools[i]] = QRectF(i * b, 0, b, b); }
					for (int i = half; i < count; i++) { toolRect[tools[i]] = QRectF(W - (count - i) * b, 0, b, b); }
					leftZone  = QRectF(0, b, side, vh - b);
					rightZone = QRectF(W - side, b, side, vh - b);
				}
				else
				{
					const qreal b = qMin(side, vh / half);
					for (int i = 0; i < half; i++)     { toolRect[tools[i]] = QRectF(0, i * b, side, b); }
					for (int i = half; i < count; i++) { toolRect[tools[i]] = QRectF(W - side, (i - half) * b, side, b); }
				}
				keyboard->setGeometry(QRectF(0, vh, W, kh).toRect());
			}
			else
			{
				const qreal strip  = qMin(46.0, W / count);
				const qreal minPad = (wantPad || keys) ? qMin(250.0, H * 0.45) : 0;
				const qreal room = H - strip - minPad;
				const qreal vh = (!passive || !(wantPad || keys)) ? room : qMin(W / aspect, room);

				video = QRectF(0, 0, W, vh);
				for (int i = 0; i < count; i++)
				{
					toolRect[tools[i]] = QRectF(i * W / count, vh, W / count, strip);
				}
				const QRectF rest(0, vh + strip, W, H - vh - strip);
				if (keys)
				{
					const qreal kh = qMin(rest.height(), 330.0);
					keyboard->setGeometry(QRectF(0, H - kh, W, kh).toRect());
				}
				leftZone  = QRectF(0, rest.top(), W * 0.5, rest.height());
				rightZone = QRectF(W * 0.5, rest.top(), W * 0.5, rest.height());
			}
			viewport->setGeometry(video.toRect());

			if (showPad) { arrangePad(leftZone, rightZone); }
			update();
		}

		void arrangePad(const QRectF &left, const QRectF &right)
		{
			const qreal shoulder = qBound(26.0, left.height() * 0.15, 52.0);
			const qreal pill     = qMin(34.0, left.height() * 0.12);

			// Shoulder buttons in the outer corners, like on the pad
			const qreal sw = qMin(left.width() - 12, 170.0);
			lRect = QRectF(left.left() + 6, left.top() + 6, sw, shoulder);
			rRect = QRectF(right.right() - 6 - sw, right.top() + 6, sw, shoulder);

			const QRectF dz = left.adjusted(6, shoulder + 12, -6, -pill - 14);
			const QRectF bz = right.adjusted(6, shoulder + 12, -6, -pill - 14);
			dpad.r = qMin(qMin(dz.width(), dz.height()) / 2, 115.0);
			dpad.c = dz.center();

			const qreal r = qMin(qMin(bz.width() / 4.5, bz.height() / 3.4), 54.0);
			const QPointF c = bz.center();
			btnB = { c + QPointF(-r * 1.15,  r * 0.55), r };
			btnA = { c + QPointF( r * 1.15, -r * 0.55), r };

			// On a tall screen everything stays within reach of the thumbs
			lRect.moveTop(qMax(lRect.top(), dpad.c.y() - dpad.r - shoulder - 34));
			rRect.moveTop(lRect.top());
			const qreal pillY = qMin(left.bottom() - pill / 2 - 6, dpad.c.y() + dpad.r + pill / 2 + 34);

			const qreal pw = qMin(left.width() * 0.5, 92.0);
			selectRect = QRectF(0, 0, pw, pill);
			startRect  = selectRect;
			if (landscape)
			{
				selectRect.moveCenter(QPointF(left.center().x(), pillY));
				startRect.moveCenter(QPointF(right.center().x(), pillY));
			}
			else
			{
				selectRect.moveCenter(QPointF(left.right() - pw / 2 - 8, pillY));
				startRect.moveCenter(QPointF(right.left() + pw / 2 + 8, pillY));
			}
		}

		//--- input ----------------------------------------------------------
		enum PointKind { POINT_NOTHING, POINT_TOOL, POINT_BUTTONS, POINT_DPAD };

		struct Point
		{
			PointKind kind = POINT_NOTHING;
			int       tool = TOOL_NONE;
			uint32_t  bits = 0;
		};

		static bool hit(const Round &b, const QPointF &p, qreal slack)
		{
			return std::hypot(p.x() - b.c.x(), p.y() - b.c.y()) <= b.r * slack;
		}

		uint32_t dpadBits(const QPointF &p) const
		{
			const qreal dx = p.x() - dpad.c.x(), dy = p.y() - dpad.c.y();

			if (std::hypot(dx, dy) < dpad.r * 0.18) { return 0; }

			// 8 sectors; straight directions get 54 degrees and diagonals 36
			const qreal limit = 0.51; // tan(27 deg)
			uint32_t bits = 0;
			if (std::fabs(dx) > std::fabs(dy) * limit) { bits |= (dx < 0) ? PAD_LEFT : PAD_RIGHT; }
			if (std::fabs(dy) > std::fabs(dx) * limit) { bits |= (dy < 0) ? PAD_UP   : PAD_DOWN;  }
			return bits;
		}

		uint32_t buttonBits(const QPointF &p) const
		{
			uint32_t bits = 0;

			// The areas overlap in between, to press two with one thumb
			if (hit(btnA, p, 1.3)) { bits |= PAD_A; }
			if (hit(btnB, p, 1.3)) { bits |= PAD_B; }
			if (bits == 0)
			{
				if      (lRect.adjusted(-6, -6, 6, 6).contains(p))      { bits = PAD_L; }
				else if (rRect.adjusted(-6, -6, 6, 6).contains(p))      { bits = PAD_R; }
				else if (selectRect.adjusted(-6, -8, 6, 8).contains(p)) { bits = PAD_SELECT; }
				else if (startRect.adjusted(-6, -8, 6, 8).contains(p))  { bits = PAD_START; }
			}
			return bits;
		}

		void pointDown(int id, const QPointF &pos) override
		{
			Point pt;

			for (int i = 0; i < TOOL_COUNT; i++)
			{
				if (toolRect[i].contains(pos))
				{
					pt.kind = POINT_TOOL;
					pt.tool = i;
				}
			}
			if ((pt.kind == POINT_NOTHING) && showPad)
			{
				pt.bits = buttonBits(pos);
				if (pt.bits != 0)
				{
					pt.kind = POINT_BUTTONS;
				}
				else if (hit(dpad, pos, 1.35))
				{
					pt.kind = POINT_DPAD;
					pt.bits = dpadBits(pos);
				}
				else if (viewport && !viewport->geometry().contains(pos.toPoint()))
				{
					pt.kind = POINT_BUTTONS; // may still slide onto a button
				}
			}
			points[id] = pt;
			publish();
		}

		void pointMove(int id, const QPointF &pos) override
		{
			auto it = points.find(id);

			if (it == points.end()) { return; }

			if      (it->second.kind == POINT_DPAD)    { it->second.bits = dpadBits(pos); }
			else if (it->second.kind == POINT_BUTTONS) { it->second.bits = buttonBits(pos); }
			else { return; }

			publish();
		}

		void pointUp(int id, const QPointF &pos) override
		{
			auto it = points.find(id);

			if (it == points.end()) { return; }

			const Point pt = it->second;
			points.erase(it);
			publish();

			if ((pt.kind == POINT_TOOL) && (pt.tool != TOOL_REWIND) && toolRect[pt.tool].contains(pos))
			{	// Not from inside the touch event: some of these run a dialog
				const int tool = pt.tool;
				QTimer::singleShot(0, this, [this, tool]() { runTool(tool); });
			}
		}

		void pointsCancelled(void) override { releaseAll(); }

		// Passes what has changed since the last time on to the game
		void publish(void)
		{
			uint32_t bits = 0;
			bool rewind = false;

			for (const auto &p : points)
			{
				bits  |= p.second.bits;
				rewind = rewind || (p.second.tool == TOOL_REWIND);
			}
			CoreController *game = win->controller().get();

			if (game != lastGame)
			{
				lastGame = game;
				sentBits = 0;
			}
			if (game)
			{
				for (int key = 0; key < GBA_KEY_MAX; key++)
				{
					const uint32_t bit = 1u << key;
					if (!((bits ^ sentBits) & bit)) { continue; }
					if (bits & bit) { game->addKey(key); } else { game->clearKey(key); }
				}
				sentBits = bits;
			}
			if (rewind != rewinding)
			{
				rewinding = rewind;
				if (auto action = win->action("holdRewind")) { action->trigger(rewind); }
			}
			update();
		}

		void trigger(const char *name)
		{
			auto action = win->action(name);
			if (action && action->isEnabled()) { action->trigger(action->booleanAction() ? !action->isActive() : true); }
		}

		void runTool(int tool)
		{
			switch (tool)
			{
				case TOOL_MENU:       win->showMenu(win->menuBar()->isHidden()); break;
				case TOOL_OPEN:       trigger("loadROM"); break;
				case TOOL_PAUSE:      if (win->controller()) { trigger("pause"); } break;
				case TOOL_TURBO:      trigger("fastForward"); break;
				case TOOL_SAVE:       runStates("saveState"); break;
				case TOOL_LOAD:       runStates("loadState"); break;
				case TOOL_KEYBOARD:
					keyboard->setVisible(keyboard->isHidden());
					releaseAll();
					arrange();
				break;
				case TOOL_PAD:        trigger("touchPad"); break;
				case TOOL_FULLSCREEN: trigger("fullscreen"); break;
				default: break;
			}
			refresh();
			update();
		}

		// The page with the nine save states; the same button leaves it again
		void runStates(const char *name)
		{
			if (LoadSaveState *states = win->stateWindow()) { states->close(); }
			else { trigger(name); }
		}

		//--- drawing --------------------------------------------------------
		void paintEvent(QPaintEvent *) override
		{
			QPainter p(this);
			const uint32_t bits = sentBits;

			if (viewport) { p.setClipRegion(QRegion(rect()) - QRegion(viewport->geometry())); }
			p.fillRect(rect(), BG_COLOR);
			p.setRenderHint(QPainter::Antialiasing);

			for (int i : tools) { drawTool(p, i); }

			if (!showPad) { return; }

			// D-pad
			const qreal r = dpad.r, a = r * 0.34;
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(38, 38, 42));
			p.drawEllipse(dpad.c, r, r);
			QPainterPath cross;
			cross.setFillRule(Qt::WindingFill);
			cross.addRoundedRect(QRectF(dpad.c.x() - a, dpad.c.y() - r * 0.94, 2 * a, r * 1.88), 6, 6);
			cross.addRoundedRect(QRectF(dpad.c.x() - r * 0.94, dpad.c.y() - a, r * 1.88, 2 * a), 6, 6);
			p.setBrush(KEY_COLOR);
			p.drawPath(cross.simplified());

			const struct { uint32_t bit; qreal x, y; } arrows[] = {
				{ PAD_UP, 0, -1 }, { PAD_DOWN, 0, 1 }, { PAD_LEFT, -1, 0 }, { PAD_RIGHT, 1, 0 } };
			for (const auto &w : arrows)
			{
				const QPointF tip  = dpad.c + QPointF(w.x, w.y) * r * 0.84;
				const QPointF base = dpad.c + QPointF(w.x, w.y) * r * 0.52;
				const QPointF side = QPointF(-w.y, w.x) * r * 0.2;
				QPolygonF tri;
				tri << tip << base + side << base - side;
				p.setBrush((bits & w.bit) ? TEXT_COLOR : QColor(112, 112, 122));
				p.drawPolygon(tri);
			}
			drawRound(p, btnA, "A", QColor(122, 62, 168),  bits & PAD_A);
			drawRound(p, btnB, "B", QColor(122, 62, 168), bits & PAD_B);
			drawPill(p, lRect, "L", bits & PAD_L);
			drawPill(p, rRect, "R", bits & PAD_R);
			drawPill(p, selectRect, "SELECT", bits & PAD_SELECT);
			drawPill(p, startRect,  "START",  bits & PAD_START);
		}

		void drawRound(QPainter &p, const Round &b, const char *text, const QColor &color, bool down)
		{
			p.setPen(Qt::NoPen);
			p.setBrush(down ? color.lighter(160) : color);
			p.drawEllipse(b.c, b.r, b.r);
			QFont f = font();
			f.setBold(true);
			f.setPixelSize(qMax(9, (int)(b.r * 0.85)));
			p.setFont(f);
			p.setPen(Qt::white);
			p.drawText(QRectF(b.c.x() - b.r, b.c.y() - b.r, 2 * b.r, 2 * b.r), Qt::AlignCenter, QLatin1String(text));
		}

		void drawPill(QPainter &p, const QRectF &r, const char *text, bool down)
		{
			p.setPen(Qt::NoPen);
			p.setBrush(down ? KEY_DOWN_COLOR : KEY_COLOR);
			p.drawRoundedRect(r, r.height() / 2, r.height() / 2);
			QFont f = font();
			f.setBold(true);
			f.setPixelSize(qMax(8, (int)(r.height() * 0.42)));
			p.setFont(f);
			p.setPen(TEXT_COLOR);
			p.drawText(r, Qt::AlignCenter, QLatin1String(text));
		}

		void drawTool(QPainter &p, int tool)
		{
			const QRectF r = toolRect[tool];

			if (r.isEmpty()) { return; }

			bool down = false, on = false;
			for (const auto &pt : points) { down = down || (pt.second.tool == tool); }
			if (tool == TOOL_PAUSE)      { on = shownPaused; }
			if (tool == TOOL_TURBO)      { on = shownTurbo; }
			if (tool == TOOL_REWIND)     { on = down; }
			if (tool == TOOL_KEYBOARD)   { on = !keyboard->isHidden(); }
			if (tool == TOOL_PAD)        { on = padVisible; }

			p.save();
			if (down)
			{
				p.fillRect(r, KEY_COLOR);
			}
			const qreal s = qMin(r.width(), r.height()) * 0.56 / 24.0;
			p.translate(r.center());
			p.scale(s, s);
			p.translate(-12, -12);
			const QColor c = on ? ON_COLOR : TEXT_COLOR;
			p.setPen(QPen(c, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			p.setBrush(Qt::NoBrush);

			switch (tool)
			{
				case TOOL_MENU:
					for (int y : { 6, 12, 18 }) { p.drawLine(3, y, 21, y); }
				break;
				case TOOL_OPEN:
					p.drawPolygon(QPolygonF() << QPointF(2, 20) << QPointF(2, 4) << QPointF(9, 4) << QPointF(11, 7)
						<< QPointF(21, 7) << QPointF(21, 20));
				break;
				case TOOL_PAUSE:
					p.setBrush(c);
					if (on)
					{
						p.drawPolygon(QPolygonF() << QPointF(6, 4) << QPointF(20, 12) << QPointF(6, 20));
					}
					else
					{
						p.drawRect(QRectF(6, 4, 3, 16));
						p.drawRect(QRectF(15, 4, 3, 16));
					}
				break;
				case TOOL_TURBO:
					p.setBrush(c);
					p.drawPolygon(QPolygonF() << QPointF(3, 5) << QPointF(11, 12) << QPointF(3, 19));
					p.drawPolygon(QPolygonF() << QPointF(13, 5) << QPointF(21, 12) << QPointF(13, 19));
				break;
				case TOOL_REWIND:
					p.setBrush(c);
					p.drawPolygon(QPolygonF() << QPointF(11, 5) << QPointF(3, 12) << QPointF(11, 19));
					p.drawPolygon(QPolygonF() << QPointF(21, 5) << QPointF(13, 12) << QPointF(21, 19));
				break;
				case TOOL_SAVE: // arrow into a tray
				case TOOL_LOAD: // arrow out of it
				{
					const bool save = (tool == TOOL_SAVE);
					p.drawPolyline(QPolygonF() << QPointF(3, 14) << QPointF(3, 21) << QPointF(21, 21) << QPointF(21, 14));
					p.drawLine(QPointF(12, 2), QPointF(12, 15));
					const qreal tip = save ? 15 : 2, back = save ? 10 : 7;
					p.drawPolyline(QPolygonF() << QPointF(7, back) << QPointF(12, tip) << QPointF(17, back));
				}
				break;
				case TOOL_KEYBOARD:
					p.drawRoundedRect(QRectF(1, 5, 22, 14), 2, 2);
					for (int x : { 6, 10, 14, 18 }) { p.drawPoint(x, 10); }
					p.drawLine(7, 15, 17, 15);
				break;
				case TOOL_PAD:
					p.drawRoundedRect(QRectF(1, 6, 22, 13), 5, 5);
					p.drawLine(QPointF(7.5, 9.8), QPointF(7.5, 15.2));
					p.drawLine(QPointF(4.8, 12.5), QPointF(10.2, 12.5));
					p.drawPoint(QPointF(15, 14));
					p.drawPoint(QPointF(19, 11));
				break;
				case TOOL_FULLSCREEN:
					p.drawPolyline(QPolygonF() << QPointF(3, 9) << QPointF(3, 3) << QPointF(9, 3));
					p.drawPolyline(QPolygonF() << QPointF(15, 3) << QPointF(21, 3) << QPointF(21, 9));
					p.drawPolyline(QPolygonF() << QPointF(21, 15) << QPointF(21, 21) << QPointF(15, 21));
					p.drawPolyline(QPolygonF() << QPointF(9, 21) << QPointF(3, 21) << QPointF(3, 15));
				break;
				default: break;
			}
			p.restore();
		}

	private:
		QGBA::Window  *win;
		QPointer<QWidget> viewport;
		TouchKeyboard *keyboard = nullptr;
		CoreController *lastGame = nullptr;   // only compared, never used
		bool passive     = true;              // the viewport has no use for touches
		bool padVisible  = true;
		bool showPad     = true;
		bool landscape   = false;
		bool shownPaused = false;
		bool shownTurbo  = false;
		bool rewinding   = false;
		uint32_t sentBits = 0;
		qreal shownAspect = 0;
		std::vector<int> tools;
		QRectF toolRect[TOOL_COUNT];
		QRectF selectRect, startRect, lRect, rRect;
		Round  dpad, btnA, btnB;
		std::map<int, Point> points;
};

//----------------------------------------------------------------------------
// Android has no window decorations, so tool windows bring their own title bar.
//----------------------------------------------------------------------------
class TouchTitleBar : public QWidget
{
	public:
		TouchTitleBar(QWidget *parent) : QWidget(parent)
		{
			setFixedHeight(34);
			setFocusPolicy(Qt::NoFocus);
			setAttribute(Qt::WA_OpaquePaintEvent);
		}
		std::function<void(void)> onKeyboard;
		std::function<void(void)> onMaximize;

		QSize sizeHint(void) const override { return QSize(160, 34); }

	protected:
		QRect button(int fromRight) const
		{
			const int w = 42;
			return QRect(width() - (fromRight + 1) * w, 0, w, height());
		}
		void paintEvent(QPaintEvent *) override
		{
			QPainter p(this);
			p.fillRect(rect(), TITLE_COLOR);
			QFont f = font();
			f.setBold(true);
			p.setFont(f);
			p.setPen(Qt::white);
			QString title = window()->windowTitle();
			title.remove(QStringLiteral("[*]"));
			const QRect r(10, 0, button(2).left() - 14, height());
			p.drawText(r, Qt::AlignVCenter | Qt::AlignLeft, fontMetrics().elidedText(title, Qt::ElideRight, r.width()));

			p.setRenderHint(QPainter::Antialiasing);
			p.setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap));
			QPointF c = QRectF(button(0)).center();
			p.drawLine(c + QPointF(-6, -6), c + QPointF(6, 6));
			p.drawLine(c + QPointF(-6, 6), c + QPointF(6, -6));
			c = QRectF(button(1)).center();
			p.drawRect(QRectF(c.x() - 6, c.y() - 6, 12, 12));
			c = QRectF(button(2)).center();
			p.drawRoundedRect(QRectF(c.x() - 10, c.y() - 6, 20, 12), 2, 2);
			for (int x : { -5, 0, 5 }) { p.drawPoint(c + QPointF(x, -2)); }
			p.drawLine(c + QPointF(-5, 3), c + QPointF(5, 3));
		}
		void mousePressEvent(QMouseEvent *event) override
		{
			pressed = -1;
			for (int i = 0; i < 3; i++)
			{
				if (button(i).contains(event->pos())) { pressed = i; }
			}
			grab  = event->globalPosition().toPoint() - window()->pos();
			event->accept();
		}
		void mouseMoveEvent(QMouseEvent *event) override
		{
			if ((pressed < 0) && (event->buttons() & Qt::LeftButton))
			{
				QPoint pos = event->globalPosition().toPoint() - grab;
				const QRect avail = window()->screen()->availableGeometry();
				// Keep a part of the title bar within reach
				pos.setX(qBound(avail.left() - window()->width() + 130, pos.x(), avail.right() - 80));
				pos.setY(qBound(avail.top(), pos.y(), avail.bottom() - height()));
				window()->move(pos);
			}
			event->accept();
		}
		void mouseReleaseEvent(QMouseEvent *event) override
		{
			const int b = pressed;
			pressed = -1;
			event->accept();

			if ((b < 0) || !button(b).contains(event->pos())) { return; }

			if      (b == 0) { QPointer<QWidget> w = window(); QTimer::singleShot(0, w, [w]() { if (w) { w->close(); } }); }
			else if (b == 1) { if (onMaximize) { onMaximize(); } }
			else             { if (onKeyboard) { onKeyboard(); } }
		}
	private:
		int    pressed = -1;
		QPoint grab;
};

//----------------------------------------------------------------------------
class TouchManager : public QObject
{
	public:
		TouchManager(QApplication *app) : QObject(app)
		{
			app->installEventFilter(this);

			QObject::connect(app, &QGuiApplication::applicationStateChanged, this,
				[this](Qt::ApplicationState state) { stateChanged(state); });

			if (QScreen *scr = app->primaryScreen())
			{
				QObject::connect(scr, &QScreen::availableGeometryChanged, this, [this]() { refitAll(); });
				QObject::connect(scr, &QScreen::geometryChanged, this, [this]() { refitAll(); });
			}
		}

	protected:
		bool eventFilter(QObject *obj, QEvent *event) override
		{
			switch (event->type())
			{
				case QEvent::Hide:
					if (isToolWindow(obj)) { QTimer::singleShot(0, this, [this]() { updatePause(); }); }
				break;
				case QEvent::Show:
					if (QWidget *dlg = isToolWindow(obj))
					{
						QTimer::singleShot(0, this, [this]() { updatePause(); });
						showDialog(dlg);
					}
					else if (QAbstractItemView *view = qobject_cast<QAbstractItemView*>(obj))
					{	// Lists scroll with a finger, like everywhere else on a phone
						if (!view->property("touchScroll").toBool())
						{
							view->setProperty("touchScroll", true);
							QScroller::grabGesture(view->viewport(), QScroller::TouchGesture);

							// A finger that wants to scroll must not drag a folder into another
							// one: the file dialogs really move it, without asking
							if (qobject_cast<QFileDialog*>(view->window()))
							{
								view->setDragDropMode(QAbstractItemView::NoDragDrop);
								view->setDragEnabled(false);
								view->setAcceptDrops(false);
								view->viewport()->setAcceptDrops(false);
							}
						}
					}
				break;
				case QEvent::Close:
					// Dialogs save their size in closeEvent. That has to be the size of
					// the contents, or they would grow every time they are opened.
					if (wanted.contains(obj))
					{
						QWidget *dlg = static_cast<QWidget*>(obj);
						dlg->resize(wanted.value(dlg));
						QTimer::singleShot(0, dlg, [this, dlg]() { if (dlg->isVisible()) { fit(dlg); } });
					}
				break;
				case QEvent::WindowTitleChange:
					if (QWidget *w = qobject_cast<QWidget*>(obj))
					{
						if (QWidget *bar = titleBars.value(w)) { bar->update(); }
					}
				break;
				case QEvent::KeyPress:
				case QEvent::KeyRelease:
				{
					QKeyEvent *ke = static_cast<QKeyEvent*>(event);

					if ((ke->key() == Qt::Key_Back) && obj->isWidgetType())
					{
						if (event->type() == QEvent::KeyRelease)
						{
							QTimer::singleShot(0, this, [this]() { goBack(); });
						}
						event->accept();
						return true;
					}
				}
				break;
				default:
				break;
			}
			return QObject::eventFilter(obj, event);
		}

	private:
		// The dialogs and tool windows of mGBA; not the main window, menus and tool tips
		static QWidget *isToolWindow(QObject *obj)
		{
			QWidget *w = qobject_cast<QWidget*>(obj);

			if (!w || !w->isWindow() || qobject_cast<QGBA::Window*>(w)) { return nullptr; }

			const Qt::WindowType type = w->windowType();
			return ((type == Qt::Popup) || (type == Qt::ToolTip) || (type == Qt::SplashScreen) ||
			        (w->windowFlags() & Qt::FramelessWindowHint)) ? nullptr : w;
		}

		void goBack(void)
		{
			static bool asking = false;

			if (QWidget *popup = QApplication::activePopupWidget())
			{
				popup->close();
				return;
			}
			QWidget *w = QApplication::activeModalWidget();

			if (w == nullptr) { w = QApplication::activeWindow(); }

			if ((w != nullptr) && (w != s_window))
			{
				w->close();
				return;
			}
			if (asking || !s_window) { return; }

			if (LoadSaveState *states = s_window->stateWindow())
			{
				states->close();
				return;
			}

			asking = true;
			const bool quit = QMessageBox::question(s_window, QStringLiteral("mGBA"),
				pickText("Close the emulator?", "Закрити емулятор?")) == QMessageBox::Yes;
			asking = false;

			if (quit && s_window)
			{
				s_window->close();
			}
		}

		void showDialog(QWidget *dlg)
		{
			// Android gives a new window neither the focus nor the Back key by itself
			QTimer::singleShot(0, dlg, [dlg]()
			{
				if (!dlg->isVisible()) { return; }
				dlg->raise();
				dlg->activateWindow();
			});

			if (qobject_cast<QMessageBox*>(dlg) || qobject_cast<QInputDialog*>(dlg) || qobject_cast<QProgressDialog*>(dlg))
			{	// Small, and they manage their own layout
				dlg->setMaximumWidth(dlg->screen()->availableGeometry().width() - 8);
				return;
			}
			if (!wanted.contains(dlg))
			{
				if (!decorate(dlg)) { return; }
			}
			fit(dlg);
			// The first native window comes with the size of the screen
			QTimer::singleShot(50, dlg, [this, dlg]() { if (dlg->isVisible()) { fit(dlg); } });
		}

		bool decorate(QWidget *dlg)
		{
			QMainWindow *mainWindow = qobject_cast<QMainWindow*>(dlg); // the scripting window
			QLayout *inner = dlg->layout();

			if (inner == nullptr) { return false; }

			QSize size = inner->totalSizeHint().expandedTo(inner->totalMinimumSize());

			if (dlg->testAttribute(Qt::WA_Resized))
			{	// Asked for by the dialog itself, or restored from the last time
				size = size.expandedTo(dlg->size());
				if (size.height() > dlg->screen()->availableGeometry().height())
				{
					size.setHeight(qMax(inner->totalMinimumSize().height(), dlg->screen()->availableGeometry().height() * 3 / 4));
				}
			}

			dlg->setMinimumSize(0, 0);
			dlg->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
			if (QDialog *d = qobject_cast<QDialog*>(dlg)) { d->setSizeGripEnabled(false); }

			TouchTitleBar *bar = new TouchTitleBar(dlg);
			QVBoxLayout *outer = nullptr; // where the keyboard goes

			if (mainWindow)
			{	// Cannot give its layout away: the title goes above the menu
				QMenuBar *menu = mainWindow->menuBar();
				QWidget *top = new QWidget;
				QVBoxLayout *rows = new QVBoxLayout(top);
				rows->setContentsMargins(0, 0, 0, 0);
				rows->setSpacing(0);
				rows->addWidget(bar);
				rows->addWidget(menu);
				mainWindow->setMenuWidget(top);

				QWidget *bottom = new QWidget;
				outer = new QVBoxLayout(bottom);
				outer->setContentsMargins(0, 0, 0, 0);
				outer->addWidget(mainWindow->takeCentralWidget(), 1);
				mainWindow->setCentralWidget(bottom);
				bottom->show();
				size.rheight() += menu->sizeHint().height();
			}
			else
			{
				outer = addScrollArea(dlg, inner, bar);
			}

			titleBars.insert(dlg, bar);
			wanted.insert(dlg, size);
			QObject::connect(dlg, &QObject::destroyed, this, [this](QObject *o)
			{
				titleBars.remove(o);
				wanted.remove(o);
				maximized.remove(o);
			});

			bar->onMaximize = [this, dlg]()
			{
				maximized[dlg] = !maximized.value(dlg, false);
				fit(dlg);
			};
			QPointer<TouchKeyboard> keys;
			bar->onKeyboard = [this, dlg, outer, keys]() mutable
			{
				if (!keys)
				{
					keys = new TouchKeyboard(dlg);
					keys->hide();
					outer->addWidget(keys);
				}
				keys->setVisible(keys->isHidden());
				keyboardShown[dlg] = !keys->isHidden();
				fit(dlg);
			};
			return true;
		}

		QVBoxLayout *addScrollArea(QWidget *dlg, QLayout *inner, TouchTitleBar *bar)
		{
			QWidget *content = new QWidget;
			content->setLayout(inner); // takes the widgets along

			QScrollArea *scroll = new QScrollArea(dlg);
			scroll->setFrameShape(QFrame::NoFrame);
			scroll->setFocusPolicy(Qt::NoFocus);
			scroll->setWidgetResizable(true);
			scroll->setWidget(content);

			QVBoxLayout *outer = new QVBoxLayout(dlg);
			outer->setContentsMargins(2, 2, 2, 2);
			outer->setSpacing(0);
			outer->addWidget(bar);
			outer->addWidget(scroll, 1);
			bar->show();
			content->show();
			scroll->show();
			return outer;
		}

		void fit(QWidget *dlg)
		{
			const QRect avail = dlg->screen()->availableGeometry();
			const int   bar = 34 + 4;
			const int   keys = keyboardShown.value(dlg, false) ? 6 * 34 : 0;
			const int   scrollBar = dlg->style()->pixelMetric(QStyle::PM_ScrollBarExtent);
			QRect r = avail;

			if (!maximized.value(dlg, false))
			{
				QSize s = wanted.value(dlg) + QSize(4, bar + keys);

				if (s.width()  > avail.width())  { s.rheight() += scrollBar; }
				if (s.height() > avail.height()) { s.rwidth()  += scrollBar; }
				s = s.expandedTo(QSize(qMin(260, avail.width()), 120)).boundedTo(avail.size());
				r = QRect(QPoint(0, 0), s);
				r.moveCenter(avail.center());
				if (!dlg->isModal()) { r.moveTop(avail.top()); }
			}
			dlg->setAttribute(Qt::WA_Moved);
			dlg->setGeometry(r);
		}

		void refitAll(void)
		{
			QTimer::singleShot(0, this, [this]()
			{
				for (QObject *o : wanted.keys())
				{
					QWidget *dlg = static_cast<QWidget*>(o);
					if (dlg->isVisible()) { fit(dlg); }
				}
			});
		}

		// "Pause when inactive" on a PC means that another window has the focus. Android doesn't
		// tell reliably which window has it, so here an open window of mGBA counts.
		void updatePause(void)
		{
			if (!s_window) { return; }

			bool open = false;
			for (QWidget *w : QApplication::topLevelWidgets())
			{
				open = open || (w->isVisible() && isToolWindow(w));
			}
			s_window->setCovered(open);

			if (hadDialog && !open && !background) { s_window->activateWindow(); }
			hadDialog = open;
		}

		// The system may end the app at any time once it is in the background
		void stateChanged(Qt::ApplicationState state)
		{
			if (!s_window) { return; }

#ifdef __ANDROID__
			// Comes at once. The news that the app is hidden can take ten seconds, if the home
			// screen is slow, and the app may have been ended by then.
			const bool leaving = (state != Qt::ApplicationActive);
#else
			const bool leaving = (state == Qt::ApplicationSuspended) || (state == Qt::ApplicationHidden);
#endif
			if (leaving)
			{
				if (background) { return; }
				background = true;
				if (s_consoleArea) { static_cast<TouchConsoleArea*>(s_consoleArea.data())->releaseAll(); }
				s_window->setSuspended(true);
			}
			else if ((state == Qt::ApplicationActive) && background)
			{
				background = false;
				s_window->setSuspended(false);
			}
		}

		QHash<QObject*, QPointer<QWidget>> titleBars;
		QHash<QObject*, QSize> wanted;
		QHash<QObject*, bool>  maximized;
		QHash<QObject*, bool>  keyboardShown;
		bool background  = false;
		bool hadDialog   = false;
};

#ifdef __ANDROID__
// stdout and stderr go nowhere on Android; send them to the system log
void *logThread(void *arg)
{
	const int fd = (int)(intptr_t)arg;
	char buf[1024];
	size_t n = 0;
	ssize_t r;

	while ((r = read(fd, buf + n, sizeof(buf) - 1 - n)) > 0)
	{
		n += r;
		size_t start = 0;
		for (size_t i = 0; i < n; i++)
		{
			if (buf[i] == '\n')
			{
				buf[i] = 0;
				__android_log_write(ANDROID_LOG_INFO, "mgba", buf + start);
				start = i + 1;
			}
		}
		memmove(buf, buf + start, n - start);
		n -= start;
		if (n >= sizeof(buf) - 1)
		{
			buf[n] = 0;
			__android_log_write(ANDROID_LOG_INFO, "mgba", buf);
			n = 0;
		}
	}
	return nullptr;
}

void redirectOutput(void)
{
	int fds[2];
	pthread_t thread;

	if (pipe(fds) != 0) { return; }

	setvbuf(stdout, nullptr, _IOLBF, 0);
	setvbuf(stderr, nullptr, _IONBF, 0);
	dup2(fds[1], STDOUT_FILENO);
	dup2(fds[1], STDERR_FILENO);
	close(fds[1]);

	if (pthread_create(&thread, nullptr, logThread, (void*)(intptr_t)fds[0]) == 0)
	{
		pthread_detach(thread);
	}
}

// Unpacks a file or a folder of the APK, unless an equally long copy is there already
void copyAsset(const QString &name, const QString &destDir)
{
	const QString from = QStringLiteral("assets:/") + name, to = destDir + '/' + name;
	const QStringList children = QDir(from).entryList();

	if (!children.isEmpty())
	{
		for (const QString &child : children) { copyAsset(name + '/' + child, destDir); }
		return;
	}
	if (QFileInfo(from).size() == QFileInfo(to).size()) { return; }

	QDir().mkpath(QFileInfo(to).path());
	QFile::remove(to);
	if (QFile::copy(from, to)) { QFile::setPermissions(to, QFile::ReadOwner | QFile::WriteOwner); }
}
#endif

} // namespace

//----------------------------------------------------------------------------
QString TouchUi::text(const char *english, const char *ukrainian)
{
	return pickText(english, ukrainian);
}
//----------------------------------------------------------------------------
void TouchUi::setupEnvironment()
{
#ifdef __ANDROID__
	redirectOutput();

	// Set by EmulatorActivity: the shared storage if the app may use it. Qt points HOME
	// at the private folder of the app, which no file dialog should start in.
	if (const char *storage = getenv("MGBA_ANDROID_STORAGE"))
	{
		setenv("HOME", storage, 1);
		if (chdir(storage) != 0) { perror("chdir"); }
	}
	// SDL is only used for sound and gamepads. Qt owns the screen.
	setenv("SDL_VIDEODRIVER", "dummy", 1);
	setenv("SDL_ACCELEROMETER_AS_JOYSTICK", "0", 1);
#endif
}
//----------------------------------------------------------------------------
void TouchUi::preInit(ConfigController &config)
{
#ifdef __ANDROID__
	// A long press is the right mouse button, which opens the context menus
	qputenv("QT_ANDROID_ENABLE_RIGHT_MOUSE_FROM_LONG_PRESS", "1");
#endif
	// The system file picker returns content URLs, not paths the core could open
	QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
	QCoreApplication::setAttribute(Qt::AA_DontUseNativeMenuBar);

	if (!qEnvironmentVariableIsSet("QT_SCALE_FACTOR"))
	{
		const int percent = qBound(40, config.getOption("touchScale", DEFAULT_SCALE).toInt(), 200);
		qputenv("QT_SCALE_FACTOR", QByteArray::number(percent / 100.0));
	}
	if (config.getOption("lastDirectory").isEmpty())
	{
		const QDir home(QDir::homePath());
		config.setOption("lastDirectory", home.exists("Download") ? home.filePath("Download") : home.path());
	}
}
//----------------------------------------------------------------------------
void TouchUi::init(QApplication &app)
{
	// The style of the phone is neither complete nor the same everywhere
	QApplication::setStyle(new TouchStyle);

	const QColor window(53, 53, 53), base(25, 25, 25), disabled(128, 128, 128), accent(0, 88, 208);
	QPalette dark;
	dark.setColor(QPalette::Window, window);
	dark.setColor(QPalette::WindowText, Qt::white);
	dark.setColor(QPalette::Base, base);
	dark.setColor(QPalette::AlternateBase, window);
	dark.setColor(QPalette::ToolTipBase, accent);
	dark.setColor(QPalette::ToolTipText, Qt::white);
	dark.setColor(QPalette::Text, Qt::white);
	dark.setColor(QPalette::Button, window);
	dark.setColor(QPalette::ButtonText, Qt::white);
	dark.setColor(QPalette::Link, QColor(198, 238, 255));
	dark.setColor(QPalette::Highlight, accent);
	dark.setColor(QPalette::HighlightedText, Qt::white);
	dark.setColor(QPalette::PlaceholderText, QColor(Qt::white).darker());
	dark.setColor(QPalette::Disabled, QPalette::ButtonText, disabled);
	dark.setColor(QPalette::Disabled, QPalette::WindowText, disabled);
	dark.setColor(QPalette::Disabled, QPalette::Text, disabled);
	dark.setColor(QPalette::Disabled, QPalette::Light, window);
	QApplication::setPalette(dark);

#ifdef __ANDROID__
	// Files that a PC installation has next to the program
	copyAsset(QStringLiteral("nointro.dat"), dataDir());
	copyAsset(QStringLiteral("scripts"), ConfigController::configDir());
#endif
	new TouchManager(&app);
}
//----------------------------------------------------------------------------
QString TouchUi::dataDir()
{
	return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}
//----------------------------------------------------------------------------
QWidget *TouchUi::createConsoleArea(QGBA::Window *window)
{
	s_window = window;
	s_consoleArea = new TouchConsoleArea(window);
	return s_consoleArea;
}
//----------------------------------------------------------------------------
void TouchUi::setViewport(QWidget *widget)
{
	if (s_consoleArea) { static_cast<TouchConsoleArea*>(s_consoleArea.data())->setViewport(widget); }
}
//----------------------------------------------------------------------------
void TouchUi::prepareWindow(QWidget *widget)
{
	// Android gives every plain window the whole screen, but not dialogs
	if (widget->isWindow() && !widget->isVisible() && (widget->windowType() == Qt::Window))
	{
		widget->setWindowFlags((widget->windowFlags() & ~Qt::WindowType_Mask) | Qt::Dialog);
	}
}
//----------------------------------------------------------------------------
void TouchUi::addMenu(QGBA::Window *window, ActionMapper &actions, const QString &parent)
{
	actions.addMenu(pickText("Touch screen", "Сенсорний екран"), "touch", parent);

	actions.addBooleanAction(pickText("Show on-screen pad", "Показувати кнопки на екрані"), "touchPad", [](bool on)
	{
		if (s_consoleArea) { static_cast<TouchConsoleArea*>(s_consoleArea.data())->setPadVisible(on); }
	}, "touch")->setActive(window->config()->getOption("touchPad", 1).toInt());

	actions.addMenu(pickText("Interface size", "Розмір інтерфейсу"), "touchScale", "touch");
	const int current = window->config()->getOption("touchScale", DEFAULT_SCALE).toInt();
	auto choices = std::make_shared<QMap<int, std::weak_ptr<Action>>>();

	for (int percent : { 50, 60, 70, 80, 90, 100, 120, 140 })
	{
		auto choice = actions.addAction(QStringLiteral("%1%").arg(percent), QStringLiteral("touchScale.%1").arg(percent),
			[window, percent, choices]()
		{
			window->config()->setOption("touchScale", percent);
			window->config()->write();
			for (auto it = choices->begin(); it != choices->end(); ++it)
			{
				if (auto other = it.value().lock()) { other->setActive(it.key() == percent); }
			}
			QMessageBox::information(window, QStringLiteral("mGBA"),
				pickText("The new size is used the next time mGBA starts.",
				         "Новий розмір запрацює після перезапуску mGBA."));
		}, "touchScale");
		choice->setExclusive();
		choice->setActive(percent == current);
		choices->insert(percent, choice);
	}
}
