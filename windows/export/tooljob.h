#pragma once

#include <qt_windows.h>
#include <QProcess>
#include <memory>
#include <vector>

namespace Mucke::WindowsFile {

// Jedes Analyse- oder Exportprogramm bleibt samt Kindprozessen an die
// Lebensdauer seines QProcess gebunden. Die Zuweisung erfolgt schon beim
// Start, damit auch ein sofortiges Beenden keine Helfer zurücklässt.
class ToolJob {
    HANDLE job = nullptr;
    STARTUPINFOEXW startup{};
    std::vector<unsigned char> storage;
    bool initialized = false;
public:
    ToolJob() = default;
    ToolJob(const ToolJob &) = delete;
    ToolJob &operator=(const ToolJob &) = delete;
    ~ToolJob() {
        if (initialized) DeleteProcThreadAttributeList(startup.lpAttributeList);
        if (job) CloseHandle(job);
    }
    static bool bind(QProcess *process) {
        auto owner = std::make_shared<ToolJob>();
        owner->job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!owner->job || !SetInformationJobObject(owner->job, JobObjectExtendedLimitInformation,
                                                     &limits, sizeof(limits))) return false;
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        if (!size) return false;
        owner->storage.resize(size);
        auto &attributes = owner->startup.lpAttributeList;
        attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(owner->storage.data());
        if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) return false;
        owner->initialized = true;
        if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                       &owner->job, sizeof(HANDLE), nullptr, nullptr)) return false;
        process->setCreateProcessArgumentsModifier([owner](QProcess::CreateProcessArguments *args) {
            if (args->flags & EXTENDED_STARTUPINFO_PRESENT) {
                // Keine von einer anderen Qt-Version belegten Attribute überschreiben.
                args->applicationName = L"";
                return;
            }
            owner->startup.StartupInfo = *args->startupInfo;
            owner->startup.StartupInfo.cb = sizeof(STARTUPINFOEXW);
            args->startupInfo = &owner->startup.StartupInfo;
            args->flags |= EXTENDED_STARTUPINFO_PRESENT;
        });
        return true;
    }
};
}
