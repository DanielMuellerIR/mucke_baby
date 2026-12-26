#include "titlebar.h"

#include <QApplication>
#include <QEvent>
#include <QWidget>
#include <windows.h>
#include <dwmapi.h>

namespace Mucke {
namespace {
COLORREF nativeColor(QColor color) {
    return RGB(color.red(), color.green(), color.blue());
}
} // namespace

WindowsTitleBar::WindowsTitleBar(QWidget *owner) : mainWindow(owner) {
    qApp->installEventFilter(this);
}

void WindowsTitleBar::setColors(QColor background, QColor foreground) {
    caption = background;
    text = foreground;
    for (auto *window : QApplication::topLevelWidgets())
        apply(window);
}

bool WindowsTitleBar::eventFilter(QObject *watched, QEvent *event) {
    // Beim Anheften des Miniplayers kann Qt das native Fenster neu erzeugen.
    if (event->type() == QEvent::Show || event->type() == QEvent::WinIdChange ||
        event->type() == QEvent::ThemeChange || event->type() == QEvent::ApplicationPaletteChange) {
        if (auto *widget = qobject_cast<QWidget *>(watched))
            apply(widget);
    }
    return false;
}

void WindowsTitleBar::apply(QWidget *window) const {
    if (!caption.isValid() || !window->internalWinId() ||
        (window->windowType() != Qt::Window && window->windowType() != Qt::Dialog))
        return;
    auto *owner = window;
    while (owner && owner != mainWindow) owner = owner->parentWidget();
    if (!owner) return;

    HIGHCONTRASTW contrast{sizeof(HIGHCONTRASTW)};
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0)) return;
    const bool systemColors = (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
    const COLORREF background = systemColors ? DWMWA_COLOR_DEFAULT : nativeColor(caption);
    const COLORREF foreground = systemColors ? DWMWA_COLOR_DEFAULT : nativeColor(text);
    const BOOL dark = !systemColors && caption.lightness() < 128;
    const auto hwnd = reinterpret_cast<HWND>(window->internalWinId());
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &background, sizeof(background));
    DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &foreground, sizeof(foreground));
}

} // namespace Mucke
