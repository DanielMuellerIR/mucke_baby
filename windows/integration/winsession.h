#pragma once
#include <functional>
#include <memory>

namespace Mucke {
class WindowsSessionMonitor {
public:
    using SleepHandler = std::function<void(bool)>;
    using EndHandler = std::function<void()>;

    WindowsSessionMonitor(SleepHandler sleep, EndHandler end);
    ~WindowsSessionMonitor();
    bool isAvailable() const;

private:
    class Impl;
    std::unique_ptr<Impl> d;
};
}
