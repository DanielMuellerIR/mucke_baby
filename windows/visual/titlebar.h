#pragma once

#include <QColor>
#include <QObject>

class QWidget;

namespace Mucke {

// Die Titelleiste bleibt ein natives Windows-Bedienelement.
class WindowsTitleBar final : public QObject {
public:
    explicit WindowsTitleBar(QWidget *owner);
    void setColors(QColor background, QColor foreground);

private:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void apply(QWidget *window) const;

    QWidget *mainWindow;
    QColor caption, text;
};

} // namespace Mucke
