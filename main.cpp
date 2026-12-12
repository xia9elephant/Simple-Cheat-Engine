#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <commctrl.h>
#include <psapi.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include "MemoryScanner.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <iomanip>
#include <locale>
#include <memory>
#include <new>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

namespace {

constexpr int IDC_SELECT_PROGRAM = 1001;
constexpr int IDC_PROCESS_EDIT = 1002;
constexpr int IDC_SCAN_VALUE = 1003;
constexpr int IDC_SCAN_BUTTON = 1004;
constexpr int IDC_RESTART = 1005;
constexpr int IDC_RESULT_LIST = 1006;
constexpr int IDC_CELL_EDIT = 1007;

constexpr UINT WM_SCAN_FINISHED = WM_APP + 42;
constexpr UINT_PTR TIMER_REFRESH_RESULTS = 1;
constexpr UINT TIMER_REFRESH_INTERVAL_MS = 500;

constexpr int IDC_PROCESS_LIST = 2001;
constexpr int IDC_PROCESS_HINT = 2002;

constexpr WORD kDialogButtonClass = 0x0080;
constexpr WORD kDialogEditClass = 0x0081;
constexpr WORD kDialogStaticClass = 0x0082;

HINSTANCE g_instance = nullptr;
HWND g_mainWindow = nullptr;
HWND g_selectButton = nullptr;
HWND g_processEdit = nullptr;
HWND g_scanValueEdit = nullptr;
HWND g_scanButton = nullptr;
HWND g_restartButton = nullptr;
HWND g_resultList = nullptr;
HWND g_cellEdit = nullptr;
HWND g_hint = nullptr;
HWND g_status = nullptr;

HFONT g_uiFont = nullptr;
UINT g_dpi = 96;

MemoryScanner g_scanner;
bool g_scanStarted = false;
bool g_scanInProgress = false;
bool g_scanWasFirst = false;
std::thread g_scanThread;
int g_cellEditRow = -1;
int g_cellEditSubItem = -1;
WNDPROC g_cellEditOriginalProc = nullptr;

struct ProcessEntry {
    DWORD pid = 0;
    SIZE_T memoryBytes = 0;
    std::wstring name;
    std::wstring displayName;
    std::wstring executablePath;
    int iconIndex = -1;
};

struct AggregatedResult {
    std::wstring text;
    size_t representativeIndex = 0;
};

struct ScanCompletion {
    bool success = false;
};

struct ProcessPickerContext {
    std::vector<ProcessEntry> entries;
    HIMAGELIST imageList = nullptr;
    std::wstring selectedName;
    DWORD selectedPid = 0;
    bool accepted = false;
};

int Scale(int value) {
    return MulDiv(value, static_cast<int>(g_dpi), 96);
}

HFONT CreateUiFont() {
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);

    if (SystemParametersInfoW(
            SPI_GETNONCLIENTMETRICS,
            sizeof(metrics),
            &metrics,
            0)) {
        LOGFONTW font = metrics.lfMessageFont;
        font.lfWeight = FW_NORMAL;
        return CreateFontIndirectW(&font);
    }

    LOGFONTW fallback{};
    fallback.lfHeight =
        -MulDiv(9, static_cast<int>(g_dpi), 72);
    fallback.lfWeight = FW_NORMAL;
    fallback.lfCharSet = DEFAULT_CHARSET;
    fallback.lfQuality = CLEARTYPE_QUALITY;
    lstrcpynW(
        fallback.lfFaceName,
        L"Microsoft YaHei UI",
        LF_FACESIZE);
    return CreateFontIndirectW(&fallback);
}

void ApplyFont(HWND control) {
    if (control != nullptr && g_uiFont != nullptr) {
        SendMessageW(
            control,
            WM_SETFONT,
            reinterpret_cast<WPARAM>(g_uiFont),
            TRUE);
    }
}

void ApplyAllFonts() {
    ApplyFont(g_selectButton);
    ApplyFont(g_processEdit);
    ApplyFont(g_scanValueEdit);
    ApplyFont(g_scanButton);
    ApplyFont(g_restartButton);
    ApplyFont(g_resultList);
    ApplyFont(g_hint);
    ApplyFont(g_status);
}

void SetScanControlsEnabled(bool enabled) {
    const BOOL value = enabled ? TRUE : FALSE;
    EnableWindow(g_selectButton, value);
    EnableWindow(g_scanValueEdit, value);
    EnableWindow(g_scanButton, value);
    EnableWindow(g_restartButton, value);
    EnableWindow(g_resultList, value);
}

void RecreateUiFont() {
    HFONT newFont = CreateUiFont();
    if (newFont == nullptr) {
        return;
    }

    HFONT oldFont = g_uiFont;
    g_uiFont = newFont;
    ApplyAllFonts();

    if (oldFont != nullptr) {
        DeleteObject(oldFont);
    }
}

void SetStatusText(const std::wstring& text) {
    SetWindowTextW(g_status, text.c_str());
}

void SetEditPlaceholder(HWND edit, LPCWSTR text) {
    SendMessageW(
        edit,
        EM_SETCUEBANNER,
        TRUE,
        reinterpret_cast<LPARAM>(text));
}

std::wstring FormatResultValue(double value) {
    if (!std::isfinite(value)) {
        return L"读取失败";
    }

    std::wostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::setprecision(12) << value;
    return stream.str();
}

void ClearResultList() {
    if (g_resultList != nullptr) {
        ListView_DeleteAllItems(g_resultList);
    }
}

void FinishCellEdit(bool commit) {
    HWND edit = g_cellEdit;
    if (edit == nullptr) {
        return;
    }

    const int row = g_cellEditRow;
    const int subItem = g_cellEditSubItem;

    // 先清空全局状态，避免销毁编辑框时 WM_KILLFOCUS 重入。
    g_cellEdit = nullptr;
    g_cellEditRow = -1;
    g_cellEditSubItem = -1;

    std::wstring text;
    if (commit && IsWindow(edit)) {
        const int length = GetWindowTextLengthW(edit);
        text.resize(static_cast<size_t>(length) + 1);
        GetWindowTextW(
            edit,
            text.data(),
            static_cast<int>(text.size()));
        text.resize(static_cast<size_t>(length));
    }

    if (commit &&
        IsWindow(g_resultList) &&
        row >= 0 &&
        subItem >= 0 &&
        row < ListView_GetItemCount(g_resultList)) {
        ListView_SetItemText(
            g_resultList,
            row,
            subItem,
            text.data());
    }

    if (IsWindow(edit)) {
        DestroyWindow(edit);
    }

    if (IsWindow(g_resultList)) {
        SetFocus(g_resultList);
    }
}

void ApplyModifications(HWND owner, int onlyRow = -1);

LRESULT CALLBACK CellEditProc(
    HWND edit,
    UINT message,
    WPARAM wParam,
    LPARAM lParam) {
    if (message == WM_KEYDOWN) {
        if (wParam == VK_RETURN) {
            const int editedRow = g_cellEditRow;
            FinishCellEdit(true);
            if (editedRow >= 0) {
                ApplyModifications(g_mainWindow, editedRow);
            }
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            FinishCellEdit(false);
            return 0;
        }
    }

    if (message == WM_KILLFOCUS) {
        if (g_cellEdit != nullptr) {
            const int editedRow = g_cellEditRow;
            FinishCellEdit(true);
            if (editedRow >= 0) {
                ApplyModifications(g_mainWindow, editedRow);
            }
        }
        return 0;
    }

    return CallWindowProcW(
        g_cellEditOriginalProc,
        edit,
        message,
        wParam,
        lParam);
}

void BeginCellEdit(int row, int subItem) {
    if (g_resultList == nullptr ||
        row < 0 ||
        subItem != 1 ||
        row >= ListView_GetItemCount(g_resultList)) {
        return;
    }

    FinishCellEdit(true);

    RECT cellRect{};
    if (!ListView_GetSubItemRect(
            g_resultList,
            row,
            subItem,
            LVIR_BOUNDS,
            &cellRect)) {
        return;
    }

    wchar_t currentText[512]{};
    ListView_GetItemText(
        g_resultList,
        row,
        0,
        currentText,
        static_cast<int>(std::size(currentText)));

    g_cellEditRow = row;
    g_cellEditSubItem = subItem;

    HWND edit = CreateWindowExW(
        WS_EX_CLIENTEDGE,
        L"EDIT",
        currentText,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        cellRect.left,
        cellRect.top,
        cellRect.right - cellRect.left,
        cellRect.bottom - cellRect.top,
        g_resultList,
        reinterpret_cast<HMENU>(
            static_cast<INT_PTR>(IDC_CELL_EDIT)),
        g_instance,
        nullptr);

    if (edit == nullptr) {
        g_cellEditRow = -1;
        g_cellEditSubItem = -1;
        return;
    }

    g_cellEdit = edit;
    g_cellEditOriginalProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(
            edit,
            GWLP_WNDPROC,
            reinterpret_cast<LONG_PTR>(CellEditProc)));

    if (g_uiFont != nullptr) {
        SendMessageW(
            edit,
            WM_SETFONT,
            reinterpret_cast<WPARAM>(g_uiFont),
            TRUE);
    }

    SendMessageW(edit, EM_SETSEL, 0, -1);
    SetFocus(edit);
}

std::vector<AggregatedResult> BuildAggregatedResults(
    const std::vector<double>& results) {
    std::vector<AggregatedResult> groups;
    std::unordered_map<std::wstring, size_t> seen;

    for (size_t i = 0; i < results.size(); ++i) {
        const std::wstring text =
            FormatResultValue(results[i]);

        if (seen.find(text) != seen.end()) {
            continue;
        }

        seen.emplace(text, groups.size());
        groups.push_back({text, i});
    }

    return groups;
}

size_t PopulateAggregatedResults(
    const std::vector<AggregatedResult>& groups) {
    FinishCellEdit(false);
    ClearResultList();

    const size_t visibleCount =
        std::min<size_t>(groups.size(), 50);

    for (size_t i = 0; i < visibleCount; ++i) {
        LVITEMW item{};
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = static_cast<int>(i);
        item.pszText = const_cast<LPWSTR>(
            groups[i].text.c_str());
        item.lParam = static_cast<LPARAM>(
            groups[i].representativeIndex);

        const int row = ListView_InsertItem(
            g_resultList,
            &item);

        if (row >= 0) {
            ListView_SetItemText(
                g_resultList,
                row,
                1,
                const_cast<LPWSTR>(L""));
        }
    }

    return groups.size();
}

size_t PopulateResultList(
    const std::vector<double>& results) {
    const std::vector<AggregatedResult> groups =
        BuildAggregatedResults(results);
    return PopulateAggregatedResults(groups);
}

bool ListMatchesAggregatedResults(
    const std::vector<AggregatedResult>& groups) {
    const size_t visibleCount =
        std::min<size_t>(groups.size(), 50);

    if (ListView_GetItemCount(g_resultList) !=
        static_cast<int>(visibleCount)) {
        return false;
    }

    for (size_t i = 0; i < visibleCount; ++i) {
        LVITEMW item{};
        item.mask = LVIF_PARAM;
        item.iItem = static_cast<int>(i);

        if (!ListView_GetItem(g_resultList, &item) ||
            item.lParam !=
                static_cast<LPARAM>(
                    groups[i].representativeIndex)) {
            return false;
        }

        wchar_t text[512]{};
        ListView_GetItemText(
            g_resultList,
            static_cast<int>(i),
            0,
            text,
            static_cast<int>(std::size(text)));

        if (groups[i].text != text) {
            return false;
        }
    }

    return true;
}

void RefreshCurrentValues() {
    if (g_scanInProgress ||
        !g_scanStarted ||
        g_resultList == nullptr ||
        g_cellEdit != nullptr) {
        return;
    }

    const std::vector<double> values =
        g_scanner.get_results();
    const std::vector<AggregatedResult> groups =
        BuildAggregatedResults(values);

    if (ListMatchesAggregatedResults(groups)) {
        return;
    }

    SendMessageW(g_resultList, WM_SETREDRAW, FALSE, 0);
    PopulateAggregatedResults(groups);
    SendMessageW(g_resultList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_resultList, nullptr, TRUE);
}

void ClearScanValue(LPCWSTR placeholder) {
    SetWindowTextW(g_scanValueEdit, L"");
    SetEditPlaceholder(g_scanValueEdit, placeholder);
}

void ResetScanControls() {
    FinishCellEdit(true);
    g_scanStarted = false;
    SetWindowTextW(g_scanButton, L"首次扫描");
    ClearScanValue(L"请输入当前数值");
    ClearResultList();
}

bool TryParseNumberText(LPCWSTR text, double& value) {
    if (text == nullptr || text[0] == L'\0') {
        return false;
    }

    wchar_t* end = nullptr;
    errno = 0;
    value = std::wcstod(text, &end);

    if (end == text || errno == ERANGE || !std::isfinite(value)) {
        return false;
    }

    while (*end != L'\0' && std::iswspace(*end)) {
        ++end;
    }

    return *end == L'\0';
}

bool TryReadNumber(HWND edit, double& value) {
    wchar_t buffer[128]{};
    const int length = GetWindowTextW(
        edit,
        buffer,
        static_cast<int>(std::size(buffer)));
    if (length <= 0) {
        return false;
    }

    return TryParseNumberText(buffer, value);
}

void ApplyModifications(HWND owner, int onlyRow) {
    if (g_scanInProgress || g_resultList == nullptr) {
        return;
    }

    FinishCellEdit(true);

    const int rowCount = ListView_GetItemCount(g_resultList);
    const int firstRow = onlyRow >= 0 ? onlyRow : 0;
    const int lastRow = onlyRow >= 0 ? onlyRow : rowCount - 1;

    if (firstRow < 0 || firstRow >= rowCount) {
        return;
    }

    bool foundPendingEdit = false;
    int appliedRows = 0;
    int failedRows = 0;
    int invalidRows = 0;

    for (int row = firstRow; row <= lastRow; ++row) {
        wchar_t newValueText[512]{};
        ListView_GetItemText(
            g_resultList,
            row,
            1,
            newValueText,
            static_cast<int>(std::size(newValueText)));

        if (newValueText[0] == L'\0') {
            continue;
        }

        foundPendingEdit = true;

        double newValue = 0.0;
        if (!TryParseNumberText(newValueText, newValue)) {
            ++invalidRows;
            ListView_SetItemText(
                g_resultList,
                row,
                1,
                const_cast<LPWSTR>(L""));
            MessageBoxW(
                owner,
                L"请输入一个有效的数字。",
                L"简易修改器",
                MB_OK | MB_ICONINFORMATION);
            continue;
        }

        try {
            LVITEMW item{};
            item.mask = LVIF_PARAM;
            item.iItem = row;

            if (!ListView_GetItem(g_resultList, &item)) {
                ++failedRows;
                continue;
            }

            const int candidateIndex =
                static_cast<int>(item.lParam);
            const std::vector<double> currentValues =
                g_scanner.get_results();

            if (candidateIndex < 0 ||
                static_cast<size_t>(candidateIndex) >=
                    currentValues.size() ||
                !std::isfinite(
                    currentValues[
                        static_cast<size_t>(candidateIndex)])) {
                ++failedRows;
                ListView_SetItemText(
                    g_resultList,
                    row,
                    1,
                    const_cast<LPWSTR>(L""));
                RefreshCurrentValues();
                MessageBoxW(
                    owner,
                    L"修改失败，该数据可能已失效",
                    L"简易修改器",
                    MB_OK | MB_ICONWARNING);
                continue;
            }

            const double oldValue =
                currentValues[
                    static_cast<size_t>(candidateIndex)];

            const MemoryScanner::BatchWriteResult result =
                g_scanner.write_all_equal(oldValue, newValue);

            if (result.succeeded == 0) {
                ++failedRows;
                ListView_SetItemText(
                    g_resultList,
                    row,
                    1,
                    const_cast<LPWSTR>(L""));
                RefreshCurrentValues();
                MessageBoxW(
                    owner,
                    L"修改失败，该数据可能已失效",
                    L"简易修改器",
                    MB_OK | MB_ICONWARNING);
                continue;
            }

            ++appliedRows;

            if (result.firstSucceededIndex >= 0) {
                g_scanner.lock_to_candidate(
                    static_cast<size_t>(
                        result.firstSucceededIndex));
            }

            ListView_SetItemText(
                g_resultList,
                row,
                1,
                const_cast<LPWSTR>(L""));
            RefreshCurrentValues();

            if (result.failed > 0) {
                ++failedRows;
                MessageBoxW(
                    owner,
                    L"部分相同数值项修改失败，可能已失效。",
                    L"简易修改器",
                    MB_OK | MB_ICONWARNING);
            }
        } catch (...) {
            ++failedRows;
            ListView_SetItemText(
                g_resultList,
                row,
                1,
                const_cast<LPWSTR>(L""));
            MessageBoxW(
                owner,
                L"修改失败，该数据可能已失效",
                L"简易修改器",
                MB_OK | MB_ICONWARNING);
        }
    }

    if (!foundPendingEdit) {
        if (onlyRow < 0) {
            SetStatusText(L"没有需要应用的修改。");
        }
        return;
    }

    if (onlyRow < 0) {
        SetStatusText(
            L"批量修改完成：成功 " +
            std::to_wstring(appliedRows) +
            L" 行，失败 " +
            std::to_wstring(failedRows + invalidRows) +
            L" 行。");
    } else if (appliedRows > 0) {
        SetStatusText(L"修改成功，已固定当前数值。");
    }
}

void ShowInvalidNumberMessage(HWND owner) {
    MessageBoxW(
        owner,
        L"请输入一个有效的数字。",
        L"简易修改器",
        MB_OK | MB_ICONINFORMATION);
    SetFocus(g_scanValueEdit);
    SendMessageW(
        g_scanValueEdit,
        EM_SETSEL,
        0,
        -1);
}

void StartBackgroundScan(HWND owner) {
    if (g_scanInProgress) {
        return;
    }

    double target = 0.0;
    if (!TryReadNumber(g_scanValueEdit, target)) {
        ShowInvalidNumberMessage(owner);
        return;
    }

    if (g_scanThread.joinable()) {
        g_scanThread.join();
    }

    FinishCellEdit(true);

    if (g_scanner.is_locked()) {
        g_scanner.reset();
        g_scanStarted = false;
    }

    g_scanInProgress = true;
    g_scanWasFirst = !g_scanStarted;

    SetScanControlsEnabled(false);
    SetWindowTextW(g_scanButton, L"扫描中...");
    SetStatusText(
        g_scanWasFirst
            ? L"正在首次扫描，请稍候..."
            : L"正在筛选，请稍候...");

    try {
        const bool firstScan = g_scanWasFirst;
        g_scanThread = std::thread(
            [owner, target, firstScan]() {
                auto* completion =
                    new (std::nothrow) ScanCompletion;
                if (completion == nullptr) {
                    PostMessageW(
                        owner,
                        WM_SCAN_FINISHED,
                        0,
                        0);
                    return;
                }

                completion->success =
                    firstScan
                        ? g_scanner.first_scan(target)
                        : g_scanner.refine_scan(target);

                if (!PostMessageW(
                        owner,
                        WM_SCAN_FINISHED,
                        0,
                        reinterpret_cast<LPARAM>(completion))) {
                    delete completion;
                }
            });
    } catch (...) {
        g_scanInProgress = false;
        SetScanControlsEnabled(true);
        SetWindowTextW(
            g_scanButton,
            g_scanStarted ? L"再次筛选" : L"首次扫描");
        SetStatusText(L"无法启动扫描。");
        MessageBoxW(
            owner,
            L"无法启动扫描线程，请稍后重试。",
            L"简易修改器",
            MB_OK | MB_ICONWARNING);
    }
}

void HandleScanFinished(HWND owner, LPARAM lParam) {
    if (g_scanThread.joinable()) {
        g_scanThread.join();
    }

    g_scanInProgress = false;
    SetScanControlsEnabled(true);

    std::unique_ptr<ScanCompletion> completion(
        reinterpret_cast<ScanCompletion*>(lParam));

    if (!completion || !completion->success) {
        SetWindowTextW(
            g_scanButton,
            g_scanStarted ? L"再次筛选" : L"首次扫描");
        SetStatusText(L"扫描失败。");
        MessageBoxW(
            owner,
            L"扫描失败，请检查程序是否仍在运行。",
            L"简易修改器",
            MB_OK | MB_ICONWARNING);
        SetFocus(g_scanValueEdit);
        return;
    }

    if (g_scanWasFirst) {
        g_scanStarted = true;
        SetWindowTextW(g_scanButton, L"再次筛选");
    } else {
        SetWindowTextW(g_scanButton, L"再次筛选");
    }

    ClearScanValue(L"请输入变化后的数值");

    const std::vector<double> results =
        g_scanner.get_results();
    const size_t resultCount =
        PopulateResultList(results);

    if (g_scanWasFirst) {
        if (resultCount == 0) {
            SetStatusText(L"首次扫描完成，但没有找到结果。");
        } else if (resultCount > 50) {
            SetStatusText(
                L"首次扫描完成，共找到 " +
                std::to_wstring(resultCount) +
                L" 个候选，当前显示前 50 条，请继续筛选。");
        } else {
            SetStatusText(
                L"首次扫描完成，共找到 " +
                std::to_wstring(resultCount) +
                L" 个候选。");
        }
    } else {
        if (resultCount == 0) {
            SetStatusText(L"筛选完成，但没有符合的结果。");
        } else if (resultCount > 50) {
            SetStatusText(
                L"筛选完成，共找到 " +
                std::to_wstring(resultCount) +
                L" 个候选，当前显示前 50 条，请继续筛选。");
        } else {
            SetStatusText(
                L"筛选完成，共找到 " +
                std::to_wstring(resultCount) +
                L" 个候选。");
        }
    }

    SetFocus(g_scanValueEdit);
}

class DialogTemplateBuilder {
public:
    DialogTemplateBuilder(
        DWORD style,
        short x,
        short y,
        short width,
        short height,
        LPCWSTR title) {
        DLGTEMPLATE header{};
        header.style = style;
        header.dwExtendedStyle = 0;
        header.cdit = 0;
        header.x = x;
        header.y = y;
        header.cx = width;
        header.cy = height;

        AppendPod(header);
        AppendWord(0);
        AppendWord(0);
        AppendString(title);
    }

    void AddControl(
        DWORD style,
        DWORD extendedStyle,
        short x,
        short y,
        short width,
        short height,
        WORD id,
        WORD classAtom,
        LPCWSTR title) {
        AlignToDword();

        DLGITEMTEMPLATE item{};
        item.style = style;
        item.dwExtendedStyle = extendedStyle;
        item.x = x;
        item.y = y;
        item.cx = width;
        item.cy = height;
        item.id = id;

        AppendPod(item);
        AppendWord(0xFFFF);
        AppendWord(classAtom);
        AppendString(title);
        AppendWord(0);
        ++itemCount_;
    }

    void AddControlClass(
        DWORD style,
        DWORD extendedStyle,
        short x,
        short y,
        short width,
        short height,
        WORD id,
        LPCWSTR className,
        LPCWSTR title) {
        AlignToDword();

        DLGITEMTEMPLATE item{};
        item.style = style;
        item.dwExtendedStyle = extendedStyle;
        item.x = x;
        item.y = y;
        item.cx = width;
        item.cy = height;
        item.id = id;

        AppendPod(item);
        AppendString(className);
        AppendString(title);
        AppendWord(0);
        ++itemCount_;
    }

    DLGTEMPLATE* GetTemplate() {
        auto* header =
            reinterpret_cast<DLGTEMPLATE*>(data_.data());
        header->cdit = itemCount_;
        return header;
    }

private:
    std::vector<BYTE> data_;
    WORD itemCount_ = 0;

    void AlignToDword() {
        while ((data_.size() % sizeof(DWORD)) != 0) {
            data_.push_back(0);
        }
    }

    template <typename T>
    void AppendPod(const T& value) {
        const auto* bytes =
            reinterpret_cast<const BYTE*>(&value);
        data_.insert(data_.end(), bytes, bytes + sizeof(T));
    }

    void AppendWord(WORD value) {
        const auto* bytes =
            reinterpret_cast<const BYTE*>(&value);
        data_.insert(data_.end(), bytes, bytes + sizeof(value));
    }

    void AppendString(LPCWSTR value) {
        if (value == nullptr) {
            AppendWord(0);
            return;
        }

        const size_t characterCount = std::wcslen(value) + 1;
        const auto* bytes =
            reinterpret_cast<const BYTE*>(value);
        data_.insert(
            data_.end(),
            bytes,
            bytes + characterCount * sizeof(WCHAR));
    }
};

std::wstring ToLowerCopy(const std::wstring& text) {
    std::wstring lower = text;
    std::transform(
        lower.begin(),
        lower.end(),
        lower.begin(),
        [](wchar_t value) {
            return static_cast<wchar_t>(
                std::towlower(value));
        });
    return lower;
}

bool IsNoiseProcessName(const std::wstring& rawName) {
    const std::wstring name = ToLowerCopy(rawName);

    const wchar_t* const keywords[] = {
        L"system",
        L"registry",
        L"csrss",
        L"wininit",
        L"services",
        L"lsass",
        L"smss"
    };

    for (const wchar_t* keyword : keywords) {
        if (name.find(keyword) != std::wstring::npos) {
            return true;
        }
    }

    const wchar_t* const backgroundNames[] = {
        L"backgroundtaskhost.exe",
        L"taskhostw.exe",
        L"unsecapp.exe",
        L"svchost.exe",
        L"dllhost.exe",
        L"conhost.exe",
        L"runtimebroker.exe",
        L"fontdrvhost.exe",
        L"searchhost.exe",
        L"searchindexer.exe",
        L"textinputhost.exe",
        L"startmenuexperiencehost.exe",
        L"shellexperiencehost.exe",
        L"applicationframehost.exe",
        L"lockapp.exe",
        L"widgetservice.exe"
    };

    for (const wchar_t* backgroundName : backgroundNames) {
        if (name == backgroundName) {
            return true;
        }
    }

    return false;
}

bool IsPathUnderDirectory(
    const std::wstring& path,
    const std::wstring& directory) {
    if (path.empty() || directory.empty()) {
        return false;
    }

    std::wstring normalizedPath = ToLowerCopy(path);
    std::wstring normalizedDirectory = ToLowerCopy(directory);

    if (normalizedDirectory.back() != L'\\') {
        normalizedDirectory.push_back(L'\\');
    }

    return normalizedPath.rfind(normalizedDirectory, 0) == 0;
}

std::wstring QueryProcessExecutablePath(DWORD pid) {
    HANDLE process = OpenProcess(
        PROCESS_QUERY_LIMITED_INFORMATION,
        FALSE,
        pid);
    if (process == nullptr) {
        return {};
    }

    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    std::wstring result;

    if (QueryFullProcessImageNameW(
            process,
            0,
            path.data(),
            &size)) {
        result.assign(path.data(), size);
    }

    CloseHandle(process);
    return result;
}

std::unordered_set<DWORD> GetVisibleProcessIds() {
    std::unordered_set<DWORD> visiblePids;

    EnumWindows(
        [](HWND window, LPARAM context) -> BOOL {
            if (!IsWindowVisible(window)) {
                return TRUE;
            }

            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);

            if (pid != 0) {
                auto* pids = reinterpret_cast<
                    std::unordered_set<DWORD>*>(context);
                pids->insert(pid);
            }

            return TRUE;
        },
        reinterpret_cast<LPARAM>(&visiblePids));

    return visiblePids;
}

SIZE_T QueryProcessMemoryBytes(DWORD pid) {
    HANDLE process = OpenProcess(
        PROCESS_QUERY_LIMITED_INFORMATION |
            PROCESS_VM_READ,
        FALSE,
        pid);

    if (process == nullptr) {
        return 0;
    }

    PROCESS_MEMORY_COUNTERS_EX counters{};
    SIZE_T bytes = 0;

    if (GetProcessMemoryInfo(
            process,
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
            sizeof(counters))) {
        bytes = counters.WorkingSetSize;
    }

    CloseHandle(process);
    return bytes;
}

std::wstring FormatMemorySize(SIZE_T bytes) {
    if (bytes == 0) {
        return L"-";
    }

    std::wostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::fixed
           << std::setprecision(1)
           << (static_cast<double>(bytes) / (1024.0 * 1024.0))
           << L" MB";
    return stream.str();
}

int GetProcessIconIndex(const ProcessEntry& process) {
    SHFILEINFOW fileInfo{};
    const UINT flags =
        SHGFI_SYSICONINDEX | SHGFI_SMALLICON;

    if (!process.executablePath.empty()) {
        const DWORD_PTR result = SHGetFileInfoW(
            process.executablePath.c_str(),
            0,
            &fileInfo,
            sizeof(fileInfo),
            flags);
        if (result != 0) {
            return fileInfo.iIcon;
        }
    }

    if (SHGetFileInfoW(
            L".exe",
            FILE_ATTRIBUTE_NORMAL,
            &fileInfo,
            sizeof(fileInfo),
            flags | SHGFI_USEFILEATTRIBUTES) != 0) {
        return fileInfo.iIcon;
    }

    return -1;
}

std::vector<ProcessEntry> EnumerateProcesses() {
    std::vector<ProcessEntry> processes;

    HANDLE snapshot =
        CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return processes;
    }

    DWORD currentSession = 0;
    const bool filterSession =
        ProcessIdToSessionId(
            GetCurrentProcessId(),
            &currentSession) != FALSE;

    const std::unordered_set<DWORD> visiblePids =
        GetVisibleProcessIds();

    wchar_t windowsDirectory[MAX_PATH]{};
    const UINT windowsLength = GetWindowsDirectoryW(
        windowsDirectory,
        static_cast<UINT>(std::size(windowsDirectory)));

    std::wstring system32Directory;
    std::wstring sysWow64Directory;
    if (windowsLength > 0 && windowsLength < MAX_PATH) {
        const std::wstring windowsRoot(
            windowsDirectory,
            windowsLength);
        system32Directory =
            windowsRoot + L"\\System32";
        sysWow64Directory =
            windowsRoot + L"\\SysWOW64";
    }

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);

    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (entry.th32ProcessID < 100 ||
                entry.szExeFile[0] == L'\0') {
                continue;
            }

            if (filterSession) {
                DWORD processSession = 0;
                if (!ProcessIdToSessionId(
                        entry.th32ProcessID,
                        &processSession) ||
                    processSession != currentSession) {
                    continue;
                }
            }

            ProcessEntry process;
            process.pid = entry.th32ProcessID;
            process.name = entry.szExeFile;

            if (IsNoiseProcessName(process.name)) {
                continue;
            }

            process.executablePath =
                QueryProcessExecutablePath(process.pid);

            if (IsPathUnderDirectory(
                    process.executablePath,
                    system32Directory) ||
                IsPathUnderDirectory(
                    process.executablePath,
                    sysWow64Directory)) {
                continue;
            }

            if (visiblePids.find(process.pid) ==
                visiblePids.end()) {
                continue;
            }

            process.memoryBytes =
                QueryProcessMemoryBytes(process.pid);

            processes.push_back(std::move(process));
        } while (Process32NextW(snapshot, &entry));
    }

    CloseHandle(snapshot);

    for (ProcessEntry& process : processes) {
        process.displayName = process.name;
    }

    std::sort(
        processes.begin(),
        processes.end(),
        [](const ProcessEntry& left, const ProcessEntry& right) {
            const std::wstring leftName =
                ToLowerCopy(left.name);
            const std::wstring rightName =
                ToLowerCopy(right.name);

            if (leftName != rightName) {
                return leftName < rightName;
            }
            return left.pid < right.pid;
        });

    return processes;
}

INT_PTR CALLBACK ProcessDialogProc(
    HWND dialog,
    UINT message,
    WPARAM wParam,
    LPARAM lParam) {
    if (message == WM_INITDIALOG) {
        auto* context =
            reinterpret_cast<ProcessPickerContext*>(lParam);
        SetWindowLongPtrW(
            dialog,
            DWLP_USER,
            reinterpret_cast<LONG_PTR>(context));

        context->entries = EnumerateProcesses();

        HWND list = GetDlgItem(dialog, IDC_PROCESS_LIST);
        ListView_SetExtendedListViewStyle(
            list,
            LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);

        SHFILEINFOW shellInfo{};
        context->imageList = reinterpret_cast<HIMAGELIST>(
            SHGetFileInfoW(
                L".exe",
                FILE_ATTRIBUTE_NORMAL,
                &shellInfo,
                sizeof(shellInfo),
                SHGFI_SYSICONINDEX |
                    SHGFI_SMALLICON |
                    SHGFI_USEFILEATTRIBUTES));

        if (context->imageList != nullptr) {
            ListView_SetImageList(
                list,
                context->imageList,
                LVSIL_SMALL);
        }

        LVCOLUMNW nameColumn{};
        nameColumn.mask =
            LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        nameColumn.pszText =
            const_cast<LPWSTR>(L"程序名");
        nameColumn.cx = Scale(220);
        nameColumn.iSubItem = 0;
        ListView_InsertColumn(list, 0, &nameColumn);

        LVCOLUMNW pidColumn{};
        pidColumn.mask =
            LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        pidColumn.pszText =
            const_cast<LPWSTR>(L"PID");
        pidColumn.cx = Scale(70);
        pidColumn.iSubItem = 1;
        ListView_InsertColumn(list, 1, &pidColumn);

        LVCOLUMNW memoryColumn{};
        memoryColumn.mask =
            LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        memoryColumn.pszText =
            const_cast<LPWSTR>(L"内存占用");
        memoryColumn.cx = Scale(105);
        memoryColumn.iSubItem = 2;
        ListView_InsertColumn(list, 2, &memoryColumn);

        RECT listRect{};
        GetClientRect(list, &listRect);
        const int pidWidth = Scale(70);
        const int memoryWidth = Scale(105);
        const int nameWidth = std::max(
            Scale(100),
            static_cast<int>(listRect.right) -
                pidWidth -
                memoryWidth -
                Scale(4));
        ListView_SetColumnWidth(list, 0, nameWidth);
        ListView_SetColumnWidth(list, 1, pidWidth);
        ListView_SetColumnWidth(list, 2, memoryWidth);

        for (size_t i = 0; i < context->entries.size(); ++i) {
            ProcessEntry& process = context->entries[i];
            process.iconIndex =
                GetProcessIconIndex(process);

            LVITEMW item{};
            item.mask = LVIF_TEXT | LVIF_PARAM | LVIF_IMAGE;
            item.iItem = static_cast<int>(i);
            item.pszText = const_cast<LPWSTR>(
                process.displayName.c_str());
            item.iImage = process.iconIndex;
            item.lParam = static_cast<LPARAM>(i);

            const int row = ListView_InsertItem(list, &item);
            if (row >= 0) {
                const std::wstring pidText =
                    std::to_wstring(process.pid);
                ListView_SetItemText(
                    list,
                    row,
                    1,
                    const_cast<LPWSTR>(pidText.c_str()));

                const std::wstring memoryText =
                    FormatMemorySize(process.memoryBytes);
                ListView_SetItemText(
                    list,
                    row,
                    2,
                    const_cast<LPWSTR>(memoryText.c_str()));
            }
        }

        if (context->entries.empty()) {
            SetDlgItemTextW(
                dialog,
                IDC_PROCESS_HINT,
                L"当前没有可选择的程序。");
            EnableWindow(GetDlgItem(dialog, IDOK), FALSE);
        }

        SetFocus(list);
        return FALSE;
    }

    auto* context = reinterpret_cast<ProcessPickerContext*>(
        GetWindowLongPtrW(dialog, DWLP_USER));

    if (message == WM_NOTIFY) {
        auto* header = reinterpret_cast<NMHDR*>(lParam);
        if (header->hwndFrom ==
                GetDlgItem(dialog, IDC_PROCESS_LIST) &&
            header->code == NM_DBLCLK) {
            HWND okButton = GetDlgItem(dialog, IDOK);
            SendMessageW(
                dialog,
                WM_COMMAND,
                MAKEWPARAM(IDOK, BN_CLICKED),
                reinterpret_cast<LPARAM>(okButton));
            return TRUE;
        }
    }

    if (message == WM_COMMAND) {
        const int controlId = LOWORD(wParam);

        if (controlId == IDOK) {
            if (context == nullptr) {
                return TRUE;
            }

            HWND list = GetDlgItem(dialog, IDC_PROCESS_LIST);
            const int selected = ListView_GetNextItem(
                list,
                -1,
                LVNI_SELECTED);

            if (selected < 0) {
                MessageBoxW(
                    dialog,
                    L"请先选择一个程序。",
                    L"选择程序",
                    MB_OK | MB_ICONINFORMATION);
                return TRUE;
            }

            LVITEMW selectedItem{};
            selectedItem.mask = LVIF_PARAM;
            selectedItem.iItem = selected;

            if (!ListView_GetItem(list, &selectedItem) ||
                selectedItem.lParam == -1 ||
                static_cast<size_t>(selectedItem.lParam) >=
                    context->entries.size()) {
                return TRUE;
            }

            const ProcessEntry& entry =
                context->entries[
                    static_cast<size_t>(selectedItem.lParam)];
            context->selectedPid = entry.pid;
            context->selectedName = entry.displayName;
            context->accepted = true;
            EndDialog(dialog, IDOK);
            return TRUE;
        }

        if (controlId == IDCANCEL) {
            EndDialog(dialog, IDCANCEL);
            return TRUE;
        }
    }

    if (message == WM_CLOSE) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }

    return FALSE;
}

void ShowProcessPicker(HWND owner) {
    DialogTemplateBuilder dialog(
        WS_POPUP | WS_CAPTION | WS_SYSMENU |
            DS_MODALFRAME | DS_CENTER,
        0,
        0,
        280,
        190,
        L"选择程序");

    dialog.AddControl(
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        0,
        10,
        10,
        260,
        14,
        IDC_PROCESS_HINT,
        kDialogStaticClass,
        L"双击程序名，或者选中后点“确定”。");

    dialog.AddControlClass(
        WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL |
            WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL |
            LVS_SHOWSELALWAYS,
        WS_EX_CLIENTEDGE,
        10,
        26,
        260,
        132,
        IDC_PROCESS_LIST,
        WC_LISTVIEWW,
        L"");

    dialog.AddControl(
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        0,
        140,
        166,
        60,
        16,
        IDOK,
        kDialogButtonClass,
        L"确定");

    dialog.AddControl(
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0,
        210,
        166,
        60,
        16,
        IDCANCEL,
        kDialogButtonClass,
        L"取消");

    ProcessPickerContext context;
    const INT_PTR result = DialogBoxIndirectParamW(
        g_instance,
        dialog.GetTemplate(),
        owner,
        ProcessDialogProc,
        reinterpret_cast<LPARAM>(&context));

    if (result != IDOK || !context.accepted) {
        return;
    }

    SetWindowTextW(g_processEdit, context.selectedName.c_str());
    ResetScanControls();

    if (!g_scanner.attach_process(context.selectedPid)) {
        SetStatusText(L"连接失败");
        MessageBoxW(
            owner,
            L"无法连接这个程序。请尝试以管理员身份运行本工具。",
            L"简易修改器",
            MB_OK | MB_ICONWARNING);
        return;
    }

    SetStatusText(L"已连接：" + context.selectedName);
    SetFocus(g_scanValueEdit);
}

void CreateControls(HWND window) {
    g_selectButton = CreateWindowExW(
        0,
        L"BUTTON",
        L"选择程序",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0,
        0,
        0,
        0,
        window,
        reinterpret_cast<HMENU>(
            static_cast<INT_PTR>(IDC_SELECT_PROGRAM)),
        g_instance,
        nullptr);

    g_processEdit = CreateWindowExW(
        WS_EX_CLIENTEDGE,
        L"EDIT",
        L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP |
            ES_READONLY | ES_AUTOHSCROLL,
        0,
        0,
        0,
        0,
        window,
        reinterpret_cast<HMENU>(
            static_cast<INT_PTR>(IDC_PROCESS_EDIT)),
        g_instance,
        nullptr);

    SetEditPlaceholder(g_processEdit, L"尚未选择程序");

    g_scanValueEdit = CreateWindowExW(
        WS_EX_CLIENTEDGE,
        L"EDIT",
        L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        0,
        0,
        0,
        0,
        window,
        reinterpret_cast<HMENU>(
            static_cast<INT_PTR>(IDC_SCAN_VALUE)),
        g_instance,
        nullptr);

    SetEditPlaceholder(g_scanValueEdit, L"请输入当前数值");

    g_scanButton = CreateWindowExW(
        0,
        L"BUTTON",
        L"首次扫描",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        0,
        0,
        0,
        0,
        window,
        reinterpret_cast<HMENU>(
            static_cast<INT_PTR>(IDC_SCAN_BUTTON)),
        g_instance,
        nullptr);

    g_restartButton = CreateWindowExW(
        0,
        L"BUTTON",
        L"重新开始",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0,
        0,
        0,
        0,
        window,
        reinterpret_cast<HMENU>(
            static_cast<INT_PTR>(IDC_RESTART)),
        g_instance,
        nullptr);

    g_resultList = CreateWindowExW(
        WS_EX_CLIENTEDGE,
        WC_LISTVIEWW,
        L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP |
            LVS_REPORT | LVS_SINGLESEL |
            LVS_SHOWSELALWAYS,
        0,
        0,
        0,
        0,
        window,
        reinterpret_cast<HMENU>(
            static_cast<INT_PTR>(IDC_RESULT_LIST)),
        g_instance,
        nullptr);

    ListView_SetExtendedListViewStyle(
        g_resultList,
        LVS_EX_FULLROWSELECT |
            LVS_EX_GRIDLINES |
            LVS_EX_DOUBLEBUFFER);

    LVCOLUMNW currentValueColumn{};
    currentValueColumn.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    currentValueColumn.pszText =
        const_cast<LPWSTR>(L"当前数值");
    currentValueColumn.cx = Scale(220);
    currentValueColumn.iSubItem = 0;
    ListView_InsertColumn(
        g_resultList,
        0,
        &currentValueColumn);

    LVCOLUMNW newValueColumn{};
    newValueColumn.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    newValueColumn.pszText =
        const_cast<LPWSTR>(L"修改为");
    newValueColumn.cx = Scale(220);
    newValueColumn.iSubItem = 1;
    ListView_InsertColumn(
        g_resultList,
        1,
        &newValueColumn);

    g_hint = CreateWindowExW(
        0,
        L"STATIC",
        L"先选择程序，再输入你在程序里看到的数值。",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
        0,
        0,
        0,
        0,
        window,
        nullptr,
        g_instance,
        nullptr);

    g_status = CreateWindowExW(
        0,
        L"STATIC",
        L"准备就绪。",
        WS_CHILD | WS_VISIBLE | SS_LEFT |
            SS_CENTERIMAGE | SS_SUNKEN,
        0,
        0,
        0,
        0,
        window,
        nullptr,
        g_instance,
        nullptr);

    RecreateUiFont();
}

void LayoutControls(HWND window) {
    RECT client{};
    GetClientRect(window, &client);

    const int margin = Scale(10);
    const int gap = Scale(6);
    const int rowHeight = Scale(28);
    const int statusHeight = Scale(24);

    const int topRowY = Scale(8);
    const int selectButtonWidth = Scale(105);

    MoveWindow(
        g_selectButton,
        margin,
        topRowY,
        selectButtonWidth,
        rowHeight,
        TRUE);

    const int processEditX =
        margin + selectButtonWidth + gap;
    const int processEditWidth = Scale(220);
    MoveWindow(
        g_processEdit,
        processEditX,
        topRowY,
        processEditWidth,
        rowHeight,
        TRUE);

    const int scanRowY =
        topRowY + rowHeight + gap;
    const int scanValueWidth = Scale(180);
    const int scanButtonWidth = Scale(90);
    const int restartButtonWidth = Scale(90);

    MoveWindow(
        g_scanValueEdit,
        margin,
        scanRowY,
        scanValueWidth,
        rowHeight,
        TRUE);

    const int scanButtonX =
        margin + scanValueWidth + gap;
    MoveWindow(
        g_scanButton,
        scanButtonX,
        scanRowY,
        scanButtonWidth,
        rowHeight,
        TRUE);

    const int restartButtonX =
        scanButtonX + scanButtonWidth + gap;
    MoveWindow(
        g_restartButton,
        restartButtonX,
        scanRowY,
        restartButtonWidth,
        rowHeight,
        TRUE);

    const int hintY =
        scanRowY + rowHeight + Scale(4);
    const int hintHeight = Scale(18);

    MoveWindow(
        g_hint,
        margin,
        hintY,
        client.right - margin * 2,
        hintHeight,
        TRUE);

    const int listX = margin;
    const int listY =
        hintY + hintHeight + Scale(4);
    const int listWidth =
        client.right - margin * 2;
    const int contentBottom =
        client.bottom - statusHeight - Scale(8);
    const int listHeight =
        std::max(Scale(90), contentBottom - listY);

    MoveWindow(
        g_resultList,
        listX,
        listY,
        listWidth,
        listHeight,
        TRUE);

    const int columnWidth =
        std::max(Scale(100), (listWidth - Scale(4)) / 2);
    ListView_SetColumnWidth(
        g_resultList,
        0,
        columnWidth);
    ListView_SetColumnWidth(
        g_resultList,
        1,
        columnWidth);

    MoveWindow(
        g_status,
        0,
        client.bottom - statusHeight,
        client.right,
        statusHeight,
        TRUE);
}

LRESULT CALLBACK MainWindowProc(
    HWND window,
    UINT message,
    WPARAM wParam,
    LPARAM lParam) {
    switch (message) {
    case WM_CREATE:
        g_mainWindow = window;
        CreateControls(window);
        LayoutControls(window);

        SetTimer(
            window,
            TIMER_REFRESH_RESULTS,
            TIMER_REFRESH_INTERVAL_MS,
            nullptr);
        return 0;

    case WM_SIZE:
        FinishCellEdit(true);
        LayoutControls(window);
        return 0;

    case WM_SCAN_FINISHED:
        HandleScanFinished(window, lParam);
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_REFRESH_RESULTS) {
            RefreshCurrentValues();
            return 0;
        }
        break;

    case WM_NOTIFY: {
        auto* header = reinterpret_cast<NMHDR*>(lParam);
        if (header->hwndFrom == g_resultList &&
            header->code == NM_DBLCLK) {
            auto* item =
                reinterpret_cast<NMITEMACTIVATE*>(lParam);
            if (item->iItem >= 0 && item->iSubItem == 1) {
                BeginCellEdit(
                    item->iItem,
                    item->iSubItem);
                return 0;
            }
        }

        break;
    }

    case WM_COMMAND:
        if (LOWORD(wParam) == IDC_SELECT_PROGRAM &&
            HIWORD(wParam) == BN_CLICKED) {
            if (!g_scanInProgress) {
                ShowProcessPicker(window);
            }
            return 0;
        }

        if (LOWORD(wParam) == IDC_SCAN_BUTTON &&
            HIWORD(wParam) == BN_CLICKED) {
            StartBackgroundScan(window);
            return 0;
        }

        if (LOWORD(wParam) == IDC_RESTART &&
            HIWORD(wParam) == BN_CLICKED) {
            if (g_scanInProgress) {
                return 0;
            }
            g_scanner.reset();
            ResetScanControls();
            SetStatusText(L"已重新开始，请输入当前数值。");
            SetFocus(g_scanValueEdit);
            return 0;
        }
        break;

    case WM_GETMINMAXINFO: {
        auto* minMax =
            reinterpret_cast<MINMAXINFO*>(lParam);
        minMax->ptMinTrackSize.x = Scale(560);
        minMax->ptMinTrackSize.y = Scale(360);
        return 0;
    }

    case WM_DPICHANGED: {
        g_dpi = HIWORD(wParam);
        RecreateUiFont();

        const auto* suggested =
            reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(
            window,
            nullptr,
            suggested->left,
            suggested->top,
            suggested->right - suggested->left,
            suggested->bottom - suggested->top,
            SWP_NOZORDER | SWP_NOACTIVATE);

        LayoutControls(window);
        return 0;
    }

    case WM_CTLCOLORSTATIC: {
        HDC deviceContext =
            reinterpret_cast<HDC>(wParam);
        HWND control = reinterpret_cast<HWND>(lParam);

        SetBkMode(deviceContext, TRANSPARENT);
        if (control == g_status) {
            return reinterpret_cast<LRESULT>(
                GetSysColorBrush(COLOR_3DFACE));
        }
        return reinterpret_cast<LRESULT>(
            GetSysColorBrush(COLOR_WINDOW));
    }

    case WM_CLOSE:
        if (g_scanInProgress) {
            MessageBoxW(
                window,
                L"扫描正在进行，请等待扫描完成后再关闭。",
                L"简易修改器",
                MB_OK | MB_ICONINFORMATION);
            return 0;
        }
        DestroyWindow(window);
        return 0;

    case WM_DESTROY:
        KillTimer(window, TIMER_REFRESH_RESULTS);

        if (g_scanThread.joinable()) {
            g_scanThread.join();
        }
        if (g_uiFont != nullptr) {
            DeleteObject(g_uiFont);
            g_uiFont = nullptr;
        }
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }

    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(
    HINSTANCE instance,
    HINSTANCE,
    PWSTR,
    int showCommand) {
    g_instance = instance;
    SetProcessDPIAware();

    HDC screen = GetDC(nullptr);
    if (screen != nullptr) {
        g_dpi = static_cast<UINT>(
            GetDeviceCaps(screen, LOGPIXELSX));
        ReleaseDC(nullptr, screen);
    }

    INITCOMMONCONTROLSEX commonControls{};
    commonControls.dwSize = sizeof(commonControls);
    commonControls.dwICC =
        ICC_STANDARD_CLASSES | ICC_LISTVIEW_CLASSES;
    InitCommonControlsEx(&commonControls);

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = MainWindowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground =
        reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    windowClass.lpszClassName = L"SimpleModifierMainWindow";

    if (RegisterClassExW(&windowClass) == 0) {
        return 0;
    }

    RECT workArea{};
    SystemParametersInfoW(
        SPI_GETWORKAREA,
        0,
        &workArea,
        0);

    int windowWidth = Scale(600);
    int windowHeight = Scale(450);
    if (workArea.right > workArea.left) {
        windowWidth = std::min(
            windowWidth,
            static_cast<int>(
                workArea.right - workArea.left) -
                Scale(32));
    }
    if (workArea.bottom > workArea.top) {
        windowHeight = std::min(
            windowHeight,
            static_cast<int>(
                workArea.bottom - workArea.top) -
                Scale(32));
    }

    HWND window = CreateWindowExW(
        WS_EX_CONTROLPARENT,
        windowClass.lpszClassName,
        L"简易修改器",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        windowWidth,
        windowHeight,
        nullptr,
        nullptr,
        instance,
        nullptr);

    if (window == nullptr) {
        return 0;
    }

    if (workArea.right > workArea.left &&
        workArea.bottom > workArea.top) {
        RECT windowRect{};
        GetWindowRect(window, &windowRect);

        const int x =
            workArea.left +
            (workArea.right - workArea.left -
             (windowRect.right - windowRect.left)) /
                2;
        const int y =
            workArea.top +
            (workArea.bottom - workArea.top -
             (windowRect.bottom - windowRect.top)) /
                2;

        SetWindowPos(
            window,
            nullptr,
            x,
            y,
            0,
            0,
            SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    ShowWindow(window, showCommand);
    UpdateWindow(window);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }

    return static_cast<int>(message.wParam);
}
