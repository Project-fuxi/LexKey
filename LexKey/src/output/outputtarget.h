#pragma once
#include <QtGlobal>
#include <QString>

namespace OutputTarget {
// Narrow compatibility policy: never switch input mode or retry; only a single
// ordinary clipboard text action targeting the observed MuMu host executables.
inline bool mumuClipboardCompatibility(const QString &exe,bool direct,bool singleText){
    return !direct&&singleText&&(exe.compare(QStringLiteral("MuMuNxMain.exe"),Qt::CaseInsensitive)==0||
                                 exe.compare(QStringLiteral("MuMuNxDevice.exe"),Qt::CaseInsensitive)==0);
}
inline int textClipboardReadyMs(bool mumu){return mumu?300:50;}
inline int clipboardRestoreMs(bool mumu){return mumu?600:160;}
inline bool sameFocusedTarget(quintptr originalWindow, quintptr originalFocus, unsigned long originalPid,
                              quintptr window, quintptr focus, unsigned long pid) {
    return originalWindow && originalFocus && originalPid &&
        originalWindow==window && originalFocus==focus && originalPid==pid;
}
// Native clipboard write, executed while the OS clipboard lock is held.
struct NativeWriteResult {
    bool installed=false;
    bool touched=false;
    unsigned long sequence=0;
};
template<class ReadSequence,class Empty,class Set>
NativeWriteResult replaceLockedClipboard(unsigned long expected,ReadSequence readSequence,Empty empty,Set set) {
    NativeWriteResult result;
    if(!expected||readSequence()!=expected)return result;
    if(!empty())return result;
    result.touched=true;
    result.installed=set();
    result.sequence=readSequence();
    return result;
}
inline bool requiresExactFocus(bool direct, bool singlePaste, bool expected, bool firstAction) {
    return direct||singlePaste||(expected&&firstAction);
}
inline bool clipboardUnchanged(unsigned long expected, unsigned long current) {
    return expected != 0 && expected == current;
}
inline bool clipboardTextUnchanged(const QString &expected, const QString &current,
                                   bool clipboardOwnedByUs) {
    return clipboardOwnedByUs && expected == current;
}
inline bool clipboardTextTransactionUnchanged(unsigned long expectedSequence,
                                             unsigned long beforeRead,
                                             unsigned long afterRead,
                                             const QString &expectedText,
                                             const QString &observedText,
                                             bool ownedByUs) {
    return clipboardUnchanged(expectedSequence, beforeRead) &&
           clipboardUnchanged(beforeRead, afterRead) &&
           clipboardTextUnchanged(expectedText, observedText, ownedByUs);
}
inline bool allows(quintptr initialWindow, unsigned long initialProcess,
                   quintptr currentWindow, unsigned long currentProcess,
                   unsigned long ownProcess, bool direct, bool stopOnSwitch) {
    if (!initialWindow || !initialProcess || initialProcess == ownProcess ||
        !currentWindow || !currentProcess || currentProcess == ownProcess) return false;
    if (direct) return currentWindow == initialWindow && currentProcess == initialProcess;
    return !stopOnSwitch || currentProcess == initialProcess;
}
}