#include "platform/globalshortcut.h"

#include <QGuiApplication>

#ifdef Q_OS_WIN
#include <QAbstractNativeEventFilter>
#include <qt_windows.h>
#elif defined(Q_OS_LINUX)
#include "platform/shortcutportal.h"

#include <QSocketNotifier>
#include <QTimer>

#include <X11/keysym.h>
#include <xcb/xcb.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#endif

namespace somium {

bool GlobalShortcut::valid(const QKeySequence &key)
{
    if (key.count() != 1)
        return false;
    const auto combination = key[0];
    const auto modifiers = combination.keyboardModifiers();
    constexpr auto supportedModifiers = Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier;
    const auto code = combination.key();
    return (modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) && !(modifiers & ~supportedModifiers)
        && ((code >= Qt::Key_A && code <= Qt::Key_Z) || (code >= Qt::Key_0 && code <= Qt::Key_9)
            || (code >= Qt::Key_F1 && code <= Qt::Key_F11) || code == Qt::Key_Space);
}

#ifdef Q_OS_WIN
struct GlobalShortcut::Platform final : QAbstractNativeEventFilter
{
    std::function<void(const QString &)> recall;
    int id = 0;
    int occupiedId = 0;

    ~Platform() override
    {
        if (id)
            UnregisterHotKey(nullptr, id);
    }

    bool start(QKeyCombination key)
    {
        const auto modifiers = key.keyboardModifiers();
        UINT flags = MOD_NOREPEAT;
        if (modifiers.testFlag(Qt::ControlModifier))
            flags |= MOD_CONTROL;
        if (modifiers.testFlag(Qt::AltModifier))
            flags |= MOD_ALT;
        if (modifiers.testFlag(Qt::ShiftModifier))
            flags |= MOD_SHIFT;
        if (modifiers.testFlag(Qt::MetaModifier))
            flags |= MOD_WIN;
        const auto code = key.key();
        const UINT virtualKey = code >= Qt::Key_F1 && code <= Qt::Key_F11
            ? VK_F1 + (code - Qt::Key_F1) : static_cast<UINT>(code);
        for (const int candidate : {0x5341, 0x5342}) {
            if (occupiedId == candidate)
                continue;
            if (!RegisterHotKey(nullptr, candidate, flags, virtualKey))
                return false;
            id = candidate;
            QCoreApplication::instance()->installNativeEventFilter(this);
            return true;
        }
        return false;
    }

    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *) override
    {
        Q_UNUSED(eventType)
        // A hotkey registered with a null window is a thread message, so Qt
        // delivers it as "windows_generic_MSG", not "windows_dispatcher_MSG"
        // (that type only covers the dispatcher's hidden window). Filtering on
        // the type made registration succeed while the callback never ran.
        const auto &event = *static_cast<const MSG *>(message);
        if (event.message != WM_HOTKEY || event.wParam != static_cast<WPARAM>(id))
            return false;
        recall({});
        return true;
    }

};
#elif defined(Q_OS_LINUX)
namespace {

template <typename Reply>
using XcbReply = std::unique_ptr<Reply, decltype(&std::free)>;

bool hasSymbol(const xcb_get_keyboard_mapping_reply_t &mapping, int keycode, int firstKey, xcb_keysym_t symbol)
{
    if (keycode < firstKey || !symbol)
        return false;
    const auto stride = mapping.keysyms_per_keycode;
    const auto *symbols = xcb_get_keyboard_mapping_keysyms(&mapping) + (keycode - firstKey) * stride;
    return std::find(symbols, symbols + stride, symbol) != symbols + stride;
}

xcb_keysym_t shortcutSymbol(Qt::Key key)
{
    if (key >= Qt::Key_F1 && key <= Qt::Key_F11)
        return XK_F1 + (key - Qt::Key_F1);
    if (key >= Qt::Key_A && key <= Qt::Key_Z)
        return XK_a + (key - Qt::Key_A);
    return static_cast<xcb_keysym_t>(key);
}

} // namespace

struct GlobalShortcut::Platform
{
    std::function<void(const QString &)> recall;
    std::unique_ptr<ShortcutPortal> portal;
    std::unique_ptr<xcb_connection_t, decltype(&xcb_disconnect)> connection{nullptr, &xcb_disconnect};
    std::unique_ptr<QSocketNotifier> notifier;
    xcb_window_t root = XCB_NONE;
    QList<xcb_keycode_t> keycodes;
    QTimer pendingRelease;

    bool start(QKeyCombination key)
    {
        int screenIndex = 0;
        connection.reset(xcb_connect(nullptr, &screenIndex));
        if (xcb_connection_has_error(connection.get()))
            return false;
        const auto *setup = xcb_get_setup(connection.get());
        auto screen = xcb_setup_roots_iterator(setup);
        for (int index = 0; index < screenIndex && screen.rem; ++index)
            xcb_screen_next(&screen);
        if (!screen.rem)
            return false;
        root = screen.data->root;
        const int firstKey = setup->min_keycode;
        const int keyCount = setup->max_keycode - firstKey + 1;
        const auto keyboardRequest = xcb_get_keyboard_mapping(connection.get(), firstKey, keyCount);
        const auto modifiersRequest = xcb_get_modifier_mapping(connection.get());
        const XcbReply<xcb_get_keyboard_mapping_reply_t> mapping{
            xcb_get_keyboard_mapping_reply(connection.get(), keyboardRequest, nullptr), &std::free};
        const XcbReply<xcb_get_modifier_mapping_reply_t> modifierMapping{
            xcb_get_modifier_mapping_reply(connection.get(), modifiersRequest, nullptr), &std::free};
        if (!mapping || !mapping->keysyms_per_keycode || !modifierMapping)
            return false;
        return grab(key, *mapping, *modifierMapping, firstKey, keyCount);
    }

    bool grab(QKeyCombination key, const xcb_get_keyboard_mapping_reply_t &mapping,
              const xcb_get_modifier_mapping_reply_t &modifierMapping, int firstKey, int keyCount)
    {
        const auto modifierMask = [&](xcb_keysym_t left, xcb_keysym_t right) -> uint16_t {
            const auto *modifierKeys = xcb_get_modifier_mapping_keycodes(&modifierMapping);
            const int width = modifierMapping.keycodes_per_modifier;
            for (int modifier = 0; modifier < 8; ++modifier) {
                for (int index = 0; index < width; ++index) {
                    const auto code = modifierKeys[modifier * width + index];
                    if (hasSymbol(mapping, code, firstKey, left) || hasSymbol(mapping, code, firstKey, right))
                        return 1 << modifier;
                }
            }
            return 0;
        };
        constexpr std::array modifierKeys = {Qt::AltModifier, Qt::MetaModifier};
        const std::array masks = {modifierMask(XK_Alt_L, XK_Alt_R), modifierMask(XK_Super_L, XK_Super_R)};
        const auto modifiers = key.keyboardModifiers();
        uint16_t base = 0;
        if (modifiers.testFlag(Qt::ControlModifier))
            base |= XCB_MOD_MASK_CONTROL;
        if (modifiers.testFlag(Qt::ShiftModifier))
            base |= XCB_MOD_MASK_SHIFT;
        for (std::size_t index = 0; index < masks.size(); ++index) {
            if (!modifiers.testFlag(modifierKeys[index]))
                continue;
            if (!masks[index] || (base & masks[index]))
                return false;
            base |= masks[index];
        }

        const auto symbol = shortcutSymbol(key.key());
        for (int offset = 0; offset < keyCount; ++offset) {
            const auto code = firstKey + offset;
            if (hasSymbol(mapping, code, firstKey, symbol))
                keycodes.append(code);
        }
        if (keycodes.isEmpty())
            return false;

        const auto numLock = modifierMask(XK_Num_Lock, 0);
        const auto scrollLock = modifierMask(XK_Scroll_Lock, 0);
        const auto capsLock = modifierMask(XK_Caps_Lock, XK_Shift_Lock);
        QList<uint16_t> states{base};
        for (const auto mask : {numLock, scrollLock, capsLock}) {
            const auto previous = states;
            for (const auto state : previous) {
                if (mask && !states.contains(state | mask))
                    states.append(state | mask);
            }
        }
        QList<xcb_void_cookie_t> grabs;
        for (const auto code : keycodes) {
            for (const auto state : states) {
                grabs.append(xcb_grab_key_checked(connection.get(), false, root, state, code,
                    XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC));
            }
        }
        for (const auto cookie : grabs) {
            const XcbReply<xcb_generic_error_t> error{xcb_request_check(connection.get(), cookie), &std::free};
            if (error)
                return false;
        }
        if (xcb_connection_has_error(connection.get()))
            return false;
        pendingRelease.setSingleShot(true);
        pendingRelease.setInterval(15);
        QObject::connect(&pendingRelease, &QTimer::timeout, [this] { pressed = false; });
        notifier = std::make_unique<QSocketNotifier>(xcb_get_file_descriptor(connection.get()), QSocketNotifier::Read);
        QObject::connect(notifier.get(), &QSocketNotifier::activated, [this] { readEvents(); });
        QTimer::singleShot(0, notifier.get(), [this] { readEvents(); });
        return true;
    }

    void readEvents()
    {
        while (auto *message = xcb_poll_for_event(connection.get())) {
            const XcbReply<xcb_generic_event_t> event{message, &std::free};
            const auto type = event->response_type;
            if (type != XCB_KEY_PRESS && type != XCB_KEY_RELEASE)
                continue;
            const auto &key = *reinterpret_cast<const xcb_key_press_event_t *>(event.get());
            if (key.event != root || !keycodes.contains(key.detail))
                continue;
            if (type == XCB_KEY_RELEASE) {
                releaseTime = key.time;
                pendingRelease.start();
                continue;
            }
            const bool repeated = pressed && (!pendingRelease.isActive() || key.time == releaseTime);
            pendingRelease.stop();
            if (!repeated) {
                pressed = true;
                recall({});
            }
        }
        if (xcb_connection_has_error(connection.get()))
            notifier->setEnabled(false);
    }

    xcb_timestamp_t releaseTime = 0;
    bool pressed = false;
};
#else
struct GlobalShortcut::Platform {};
#endif

GlobalShortcut::GlobalShortcut() = default;
GlobalShortcut::~GlobalShortcut() = default;

bool GlobalShortcut::supported()
{
#ifdef Q_OS_WIN
    return true;
#elif defined(Q_OS_LINUX)
    const auto platform = QGuiApplication::platformName();
    return platform == QStringLiteral("xcb") || platform.startsWith(u"wayland");
#else
    return false;
#endif
}

bool GlobalShortcut::activate(const QKeySequence &key, std::function<void(const QString &)> recall,
                              std::function<void()> registrationFailed)
{
    if (key.isEmpty()) {
        platform_.reset();
        return true;
    }
    if (!supported() || !valid(key))
        return false;
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    auto candidate = std::make_unique<Platform>();
#ifdef Q_OS_WIN
    if (platform_)
        candidate->occupiedId = platform_->id;
#elif defined(Q_OS_LINUX)
    if (QGuiApplication::platformName().startsWith(u"wayland")) {
        candidate->portal = std::make_unique<ShortcutPortal>(std::move(recall), std::move(registrationFailed));
        platform_ = std::move(candidate);
        platform_->portal->bind(key[0]);
        return true;
    }
#endif
    candidate->recall = std::move(recall);
    if (!candidate->start(key[0]))
        return false;
    platform_ = std::move(candidate);
    return true;
#else
    return false;
#endif
}

} // namespace somium
