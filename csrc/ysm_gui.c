#define UNICODE
#define _UNICODE
#define _CRT_SECURE_NO_WARNINGS

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <wchar.h>
#include <stdarg.h>

#ifndef GET_X_LPARAM
#define GET_X_LPARAM(lp) ((int)(short)LOWORD(lp))
#endif
#ifndef GET_Y_LPARAM
#define GET_Y_LPARAM(lp) ((int)(short)HIWORD(lp))
#endif

#define IDC_OUTPUT_EDIT 1001
#define IDC_BROWSE_OUTPUT 1002
#define IDC_ADD_FILES 1003
#define IDC_REMOVE_SELECTED 1004
#define IDC_CLEAR_FINISHED 1005
#define IDC_START 1006
#define IDC_OPEN_OUTPUT 1007
#define IDC_AUTO_OPEN 1008
#define IDC_TASKS 1009
#define IDC_LOG 1010
#define IDC_STATUS 1011
#define IDC_PROCESS_SELECTED 1012
#define IDC_REMOVE_TASK_CONTEXT 1013
#define IDC_OPEN_OUTPUT_CONTEXT 1014
#define IDC_PARALLEL_EDIT 1015

#define IDI_APP_ICON 2001

#define WM_APP_LOG (WM_APP + 1)
#define WM_APP_REFRESH (WM_APP + 2)
#define WM_APP_DONE (WM_APP + 3)

typedef enum TaskStatus {
    TASK_PENDING_DECODE = 0,
    TASK_RUNNING_DECODE = 1,
    TASK_PENDING_POST = 2,
    TASK_RUNNING_POST = 3,
    TASK_DONE = 4,
    TASK_FAILED = 5
} TaskStatus;

typedef struct TaskItem {
    wchar_t *input_path;
    wchar_t *output_dir;
    TaskStatus status;
    DWORD exit_code;
    bool queued_for_run;
    bool decode_complete;
} TaskItem;

typedef struct AppState {
    HWND hwnd;
    HWND output_label;
    HWND output_edit;
    HWND browse_button;
    HWND parallel_label;
    HWND parallel_edit;
    HWND add_button;
    HWND remove_button;
    HWND clear_button;
    HWND start_button;
    HWND open_button;
    HWND auto_open_box;
    HWND tasks_view;
    HWND progress_bar;
    HWND progress_text;
    HWND log_edit;
    HWND status_label;
    HFONT ui_font;
    HFONT mono_font;
    HANDLE *worker_threads;
    size_t worker_thread_count;
    size_t parallel_workers;
    LONG active_workers;
    LONG running_decode_workers;
    LONG running_post_workers;
    bool worker_active;
    bool stop_requested;
    bool exit_when_done;
    bool single_task_only;
    size_t single_task_index;
    DWORD processing_started_ms;
    size_t processing_total;
    CRITICAL_SECTION dispatch_lock;
    bool dispatch_lock_ready;
    CRITICAL_SECTION log_lock;
    bool log_lock_ready;
    wchar_t *pending_log_text;
    size_t pending_log_len;
    size_t pending_log_cap;
    LONG log_flush_posted;
    wchar_t repo_root[4096];
    TaskItem *tasks;
    size_t task_count;
    size_t task_capacity;
} AppState;

typedef struct ByteBuffer {
    char *data;
    size_t len;
    size_t cap;
} ByteBuffer;

typedef struct ProgressStats {
    size_t total_tasks;
    size_t decoded_tasks;
    size_t finished_tasks;
    size_t progress_units;
    size_t progress_total_units;
} ProgressStats;

static AppState *g_app = NULL;

static wchar_t *dup_wstr(const wchar_t *text) {
    size_t len = wcslen(text);
    wchar_t *copy = (wchar_t *)calloc(len + 1, sizeof(wchar_t));
    if (!copy) {
        return NULL;
    }
    memcpy(copy, text, (len + 1) * sizeof(wchar_t));
    return copy;
}

static void free_task(TaskItem *task) {
    if (!task) {
        return;
    }
    free(task->input_path);
    free(task->output_dir);
    task->input_path = NULL;
    task->output_dir = NULL;
}

static void join_path(wchar_t *dst, size_t dst_count, const wchar_t *left, const wchar_t *right) {
    if (!dst || dst_count == 0) {
        return;
    }
    dst[0] = L'\0';
    if (!left) {
        return;
    }
    _snwprintf(dst, dst_count, L"%ls", left);
    dst[dst_count - 1] = L'\0';
    size_t len = wcslen(dst);
    if (len > 0 && dst[len - 1] != L'\\' && dst[len - 1] != L'/') {
        _snwprintf(dst + len, dst_count - len, L"\\%ls", right ? right : L"");
    } else {
        _snwprintf(dst + len, dst_count - len, L"%ls", right ? right : L"");
    }
    dst[dst_count - 1] = L'\0';
}

static const wchar_t *base_name_ptr(const wchar_t *path) {
    const wchar_t *slash = wcsrchr(path, L'\\');
    const wchar_t *slash2 = wcsrchr(path, L'/');
    const wchar_t *base = path;
    if (slash && slash + 1 > base) {
        base = slash + 1;
    }
    if (slash2 && slash2 + 1 > base) {
        base = slash2 + 1;
    }
    return base;
}

static void file_stem_from_path(const wchar_t *path, wchar_t *dst, size_t dst_count) {
    const wchar_t *base = base_name_ptr(path);
    const wchar_t *dot = wcsrchr(base, L'.');
    size_t len = dot && dot > base ? (size_t)(dot - base) : wcslen(base);
    if (len >= dst_count) {
        len = dst_count - 1;
    }
    memcpy(dst, base, len * sizeof(wchar_t));
    dst[len] = L'\0';
}

static void sanitize_name(const wchar_t *src, wchar_t *dst, size_t dst_count) {
    size_t out = 0;
    if (dst_count == 0) {
        return;
    }
    for (size_t i = 0; src[i] != L'\0' && out + 1 < dst_count; ++i) {
        wchar_t ch = src[i];
        if (ch < 32 || ch == L'<' || ch == L'>' || ch == L':' || ch == L'"' || ch == L'/' ||
            ch == L'\\' || ch == L'|' || ch == L'?' || ch == L'*') {
            ch = L'_';
        }
        dst[out++] = ch;
    }
    while (out > 0 && (dst[out - 1] == L'.' || dst[out - 1] == L' ')) {
        out--;
    }
    if (out == 0 && dst_count > 1) {
        const wchar_t *fallback = L"output";
        while (*fallback && out + 1 < dst_count) {
            dst[out++] = *fallback++;
        }
    }
    dst[out] = L'\0';
}

static const wchar_t *task_status_text(TaskStatus status) {
    switch (status) {
        case TASK_PENDING_DECODE:
            return L"待解码";
        case TASK_RUNNING_DECODE:
            return L"解码中";
        case TASK_PENDING_POST:
            return L"待后处理";
        case TASK_RUNNING_POST:
            return L"后处理中";
        case TASK_DONE:
            return L"完成";
        case TASK_FAILED:
            return L"失败";
        default:
            return L"未知";
    }
}

static void set_status_text(AppState *app, const wchar_t *text) {
    if (!app || !app->status_label) {
        return;
    }
    SetWindowTextW(app->status_label, text);
}

static void append_log_text(AppState *app, const wchar_t *text) {
    if (!app || !app->log_edit || !text) {
        return;
    }
    int length = GetWindowTextLengthW(app->log_edit);
    SendMessageW(app->log_edit, EM_SETSEL, (WPARAM)length, (LPARAM)length);
    SendMessageW(app->log_edit, EM_REPLACESEL, FALSE, (LPARAM)text);
}

static bool pending_log_reserve(AppState *app, size_t want) {
    size_t next_cap;
    wchar_t *next;
    if (!app) {
        return false;
    }
    if (want <= app->pending_log_cap) {
        return true;
    }
    next_cap = app->pending_log_cap ? app->pending_log_cap * 2 : 1024;
    while (next_cap < want) {
        next_cap *= 2;
    }
    next = (wchar_t *)realloc(app->pending_log_text, next_cap * sizeof(wchar_t));
    if (!next) {
        return false;
    }
    app->pending_log_text = next;
    app->pending_log_cap = next_cap;
    return true;
}

static void post_log_owned(wchar_t *text) {
    AppState *app = g_app;
    size_t len;
    bool should_post = false;
    if (!app || !app->hwnd || !text) {
        free(text);
        return;
    }
    len = wcslen(text);
    EnterCriticalSection(&app->log_lock);
    if (pending_log_reserve(app, app->pending_log_len + len + 1)) {
        memcpy(app->pending_log_text + app->pending_log_len, text, (len + 1) * sizeof(wchar_t));
        app->pending_log_len += len;
        should_post = (InterlockedExchange(&app->log_flush_posted, 1) == 0);
    }
    LeaveCriticalSection(&app->log_lock);
    free(text);
    if (should_post) {
        PostMessageW(app->hwnd, WM_APP_LOG, 0, 0);
    }
}

static void post_logf(const wchar_t *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int needed = _vscwprintf(fmt, args);
    va_end(args);
    if (needed < 0) {
        return;
    }
    wchar_t *buffer = (wchar_t *)calloc((size_t)needed + 1, sizeof(wchar_t));
    if (!buffer) {
        return;
    }
    va_start(args, fmt);
    _vsnwprintf(buffer, (size_t)needed + 1, fmt, args);
    va_end(args);
    post_log_owned(buffer);
}

static void format_duration_brief(ULONGLONG seconds, wchar_t *buffer, size_t buffer_count) {
    ULONGLONG minutes = seconds / 60;
    ULONGLONG hours = minutes / 60;
    seconds %= 60;
    minutes %= 60;
    if (!buffer || buffer_count == 0) {
        return;
    }
    if (hours > 0) {
        _snwprintf(buffer, buffer_count, L"%lluh%llum", hours, minutes);
    } else if (minutes > 0) {
        _snwprintf(buffer, buffer_count, L"%llum%llus", minutes, seconds);
    } else {
        _snwprintf(buffer, buffer_count, L"%llus", seconds);
    }
    buffer[buffer_count - 1] = L'\0';
}

static bool task_is_terminal(TaskStatus status) {
    return status == TASK_DONE || status == TASK_FAILED;
}

static void reset_run_selection(AppState *app) {
    if (!app) {
        return;
    }
    for (size_t i = 0; i < app->task_count; ++i) {
        app->tasks[i].queued_for_run = false;
    }
}

static void collect_progress_stats(const AppState *app, ProgressStats *stats) {
    memset(stats, 0, sizeof(*stats));
    if (!app) {
        return;
    }
    if (app->processing_total > 0) {
        stats->total_tasks = app->processing_total;
        for (size_t i = 0; i < app->task_count; ++i) {
            const TaskItem *task = &app->tasks[i];
            if (!task->queued_for_run) {
                continue;
            }
            if (task->decode_complete) {
                stats->decoded_tasks++;
            }
            if (task_is_terminal(task->status)) {
                stats->finished_tasks++;
            }
        }
    } else {
        stats->total_tasks = app->task_count;
        for (size_t i = 0; i < app->task_count; ++i) {
            const TaskItem *task = &app->tasks[i];
            if (task->decode_complete) {
                stats->decoded_tasks++;
            }
            if (task_is_terminal(task->status)) {
                stats->finished_tasks++;
            }
        }
    }
    stats->progress_total_units = stats->total_tasks * 2;
    stats->progress_units = stats->decoded_tasks + stats->finished_tasks;
}

static size_t prepare_tasks_for_run(AppState *app, bool single_task_only, size_t task_index) {
    size_t total = 0;
    if (!app) {
        return 0;
    }
    reset_run_selection(app);
    if (single_task_only) {
        if (task_index >= app->task_count) {
            return 0;
        }
        app->tasks[task_index].queued_for_run = true;
        app->tasks[task_index].status = TASK_PENDING_DECODE;
        app->tasks[task_index].exit_code = 0;
        app->tasks[task_index].decode_complete = false;
        return 1;
    }
    for (size_t i = 0; i < app->task_count; ++i) {
        if (app->tasks[i].status == TASK_DONE) {
            continue;
        }
        app->tasks[i].queued_for_run = true;
        app->tasks[i].status = TASK_PENDING_DECODE;
        app->tasks[i].exit_code = 0;
        app->tasks[i].decode_complete = false;
        total++;
    }
    return total;
}

static void update_progress_bar(AppState *app) {
    if (!app || !app->progress_bar) {
        return;
    }

    ProgressStats stats;
    wchar_t progress_text[160];
    collect_progress_stats(app, &stats);

    if (stats.total_tasks == 0) {
        SendMessageW(app->progress_bar, PBM_SETRANGE32, 0, 1);
        SendMessageW(app->progress_bar, PBM_SETPOS, 0, 0);
        if (app->progress_text) {
            SetWindowTextW(app->progress_text, L"");
        }
        return;
    }

    SendMessageW(app->progress_bar, PBM_SETRANGE32, 0, (LPARAM)(stats.progress_total_units ? stats.progress_total_units : 1));
    SendMessageW(app->progress_bar, PBM_SETPOS, (WPARAM)stats.progress_units, 0);

    if (app->worker_active && app->processing_started_ms != 0) {
        wchar_t eta_text[32];
        DWORD elapsed_ms = GetTickCount() - app->processing_started_ms;
        LONG running_decode = app->running_decode_workers;
        LONG running_post = app->running_post_workers;
        if (stats.progress_units > 0 && stats.progress_units < stats.progress_total_units && elapsed_ms > 0) {
            ULONGLONG remaining = stats.progress_total_units - stats.progress_units;
            ULONGLONG eta_seconds = (ULONGLONG)((elapsed_ms / 1000.0) * ((double)remaining / (double)stats.progress_units));
            format_duration_brief(eta_seconds, eta_text, sizeof(eta_text) / sizeof(eta_text[0]));
            _snwprintf(
                progress_text,
                sizeof(progress_text) / sizeof(progress_text[0]),
                L"完成%zu/%zu  已解码%zu/%zu  ETA %ls  解码%ld 后处理%ld",
                stats.finished_tasks,
                stats.total_tasks,
                stats.decoded_tasks,
                stats.total_tasks,
                eta_text,
                running_decode,
                running_post
            );
        } else {
            _snwprintf(
                progress_text,
                sizeof(progress_text) / sizeof(progress_text[0]),
                L"完成%zu/%zu  已解码%zu/%zu  解码%ld 后处理%ld",
                stats.finished_tasks,
                stats.total_tasks,
                stats.decoded_tasks,
                stats.total_tasks,
                running_decode,
                running_post
            );
        }
        progress_text[(sizeof(progress_text) / sizeof(progress_text[0])) - 1] = L'\0';
        if (app->progress_text) {
            SetWindowTextW(app->progress_text, progress_text);
        }
    } else {
        _snwprintf(
            progress_text,
            sizeof(progress_text) / sizeof(progress_text[0]),
            L"完成%zu/%zu  已解码%zu/%zu",
            stats.finished_tasks,
            stats.total_tasks,
            stats.decoded_tasks,
            stats.total_tasks
        );
        progress_text[(sizeof(progress_text) / sizeof(progress_text[0])) - 1] = L'\0';
        if (app->progress_text) {
            SetWindowTextW(app->progress_text, progress_text);
        }
    }
}

static void update_task_row(AppState *app, size_t index) {
    LVITEMW item;
    if (!app || !app->tasks_view || index >= app->task_count) {
        return;
    }
    ZeroMemory(&item, sizeof(item));
    item.mask = LVIF_TEXT;
    item.iItem = (int)index;
    item.pszText = (LPWSTR)task_status_text(app->tasks[index].status);
    if (ListView_GetItemCount(app->tasks_view) <= (int)index) {
        ListView_InsertItem(app->tasks_view, &item);
    } else {
        ListView_SetItemText(app->tasks_view, (int)index, 0, (LPWSTR)task_status_text(app->tasks[index].status));
    }
    ListView_SetItemText(app->tasks_view, (int)index, 1, app->tasks[index].input_path);
    ListView_SetItemText(app->tasks_view, (int)index, 2, app->tasks[index].output_dir);
}

static void refresh_task_list(AppState *app) {
    if (!app || !app->tasks_view) {
        return;
    }
    int existing = ListView_GetItemCount(app->tasks_view);
    SendMessageW(app->tasks_view, WM_SETREDRAW, FALSE, 0);
    while (existing > (int)app->task_count) {
        ListView_DeleteItem(app->tasks_view, existing - 1);
        existing--;
    }
    for (size_t i = 0; i < app->task_count; ++i) {
        update_task_row(app, i);
    }
    SendMessageW(app->tasks_view, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(app->tasks_view, NULL, TRUE);
    update_progress_bar(app);
}

static wchar_t *take_pending_log_text(AppState *app) {
    wchar_t *text = NULL;
    if (!app) {
        return NULL;
    }
    EnterCriticalSection(&app->log_lock);
    if (app->pending_log_len > 0 && app->pending_log_text) {
        text = (wchar_t *)malloc((app->pending_log_len + 1) * sizeof(wchar_t));
        if (text) {
            memcpy(text, app->pending_log_text, (app->pending_log_len + 1) * sizeof(wchar_t));
        }
        app->pending_log_len = 0;
        if (app->pending_log_text) {
            app->pending_log_text[0] = L'\0';
        }
    }
    LeaveCriticalSection(&app->log_lock);
    return text;
}

static void set_controls_enabled(AppState *app, BOOL enabled) {
    if (!app) {
        return;
    }
    EnableWindow(app->output_edit, enabled);
    EnableWindow(app->browse_button, enabled);
    EnableWindow(app->parallel_edit, enabled);
    EnableWindow(app->add_button, enabled);
    EnableWindow(app->remove_button, enabled);
    EnableWindow(app->clear_button, enabled);
    EnableWindow(app->start_button, enabled);
    EnableWindow(app->open_button, TRUE);
    EnableWindow(app->auto_open_box, TRUE);
    EnableWindow(app->tasks_view, TRUE);
    DragAcceptFiles(app->hwnd, enabled);
}

static void close_worker_handles(AppState *app) {
    if (!app || !app->worker_threads) {
        return;
    }
    for (size_t i = 0; i < app->worker_thread_count; ++i) {
        if (app->worker_threads[i]) {
            CloseHandle(app->worker_threads[i]);
            app->worker_threads[i] = NULL;
        }
    }
    free(app->worker_threads);
    app->worker_threads = NULL;
    app->worker_thread_count = 0;
    app->parallel_workers = 0;
    app->active_workers = 0;
    app->running_decode_workers = 0;
    app->running_post_workers = 0;
}

static size_t parse_parallel_workers(AppState *app, BOOL show_message) {
    wchar_t buffer[32];
    wchar_t *end = NULL;
    long value;
    if (!app || !app->parallel_edit) {
        return 1;
    }
    GetWindowTextW(app->parallel_edit, buffer, (int)(sizeof(buffer) / sizeof(buffer[0])));
    value = wcstol(buffer, &end, 10);
    if (buffer[0] == L'\0' || end == buffer || (end && *end != L'\0') || value <= 0) {
        if (show_message) {
            MessageBoxW(app->hwnd, L"并行数请输入 1 到 64 之间的整数。", L"YSM 解包可视化工具", MB_OK | MB_ICONWARNING);
            SetFocus(app->parallel_edit);
        }
        SetWindowTextW(app->parallel_edit, L"8");
        return 0;
    }
    if (value > 64) {
        value = 64;
    }
    _snwprintf(buffer, sizeof(buffer) / sizeof(buffer[0]), L"%ld", value);
    buffer[(sizeof(buffer) / sizeof(buffer[0])) - 1] = L'\0';
    SetWindowTextW(app->parallel_edit, buffer);
    return (size_t)value;
}

static int get_selected_task_index(const AppState *app) {
    if (!app || !app->tasks_view) {
        return -1;
    }
    return ListView_GetNextItem(app->tasks_view, -1, LVNI_SELECTED);
}

static BOOL ensure_task_capacity(AppState *app, size_t want) {
    if (want <= app->task_capacity) {
        return TRUE;
    }
    size_t next_cap = app->task_capacity ? app->task_capacity * 2 : 8;
    while (next_cap < want) {
        next_cap *= 2;
    }
    TaskItem *next = (TaskItem *)realloc(app->tasks, next_cap * sizeof(TaskItem));
    if (!next) {
        return FALSE;
    }
    for (size_t i = app->task_capacity; i < next_cap; ++i) {
        ZeroMemory(&next[i], sizeof(TaskItem));
    }
    app->tasks = next;
    app->task_capacity = next_cap;
    return TRUE;
}

static bool output_dir_exists_in_tasks(const AppState *app, const wchar_t *candidate) {
    for (size_t i = 0; i < app->task_count; ++i) {
        if (_wcsicmp(app->tasks[i].output_dir, candidate) == 0) {
            return true;
        }
    }
    return false;
}

static BOOL build_task_output_dir(AppState *app, const wchar_t *input_path, wchar_t *dst, size_t dst_count) {
    wchar_t output_root[4096];
    wchar_t stem[512];
    wchar_t safe[512];

    GetWindowTextW(app->output_edit, output_root, (int)(sizeof(output_root) / sizeof(output_root[0])));
    file_stem_from_path(input_path, stem, sizeof(stem) / sizeof(stem[0]));
    sanitize_name(stem, safe, sizeof(safe) / sizeof(safe[0]));
    join_path(dst, dst_count, output_root, safe);
    if (!output_dir_exists_in_tasks(app, dst)) {
        return TRUE;
    }
    for (unsigned int i = 2; i < 10000; ++i) {
        wchar_t candidate_name[640];
        _snwprintf(candidate_name, sizeof(candidate_name) / sizeof(candidate_name[0]), L"%ls_%02u", safe, i);
        candidate_name[(sizeof(candidate_name) / sizeof(candidate_name[0])) - 1] = L'\0';
        join_path(dst, dst_count, output_root, candidate_name);
        if (!output_dir_exists_in_tasks(app, dst)) {
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL add_task_internal(AppState *app, const wchar_t *path, BOOL refresh_ui, BOOL log_unsupported) {
    if (!app || !path || !path[0]) {
        return FALSE;
    }
    const wchar_t *suffix = wcsrchr(path, L'.');
    if (!suffix || _wcsicmp(suffix, L".ysm") != 0) {
        if (log_unsupported) {
            post_logf(L"[跳过] 不支持的文件: %ls\r\n", path);
        }
        return FALSE;
    }
    for (size_t i = 0; i < app->task_count; ++i) {
        if (_wcsicmp(app->tasks[i].input_path, path) == 0) {
            return TRUE;
        }
    }
    if (!ensure_task_capacity(app, app->task_count + 1)) {
        return FALSE;
    }
    wchar_t output_dir[4096];
    if (!build_task_output_dir(app, path, output_dir, sizeof(output_dir) / sizeof(output_dir[0]))) {
        return FALSE;
    }
    TaskItem *task = &app->tasks[app->task_count];
    task->input_path = dup_wstr(path);
    task->output_dir = dup_wstr(output_dir);
    if (!task->input_path || !task->output_dir) {
        free_task(task);
        return FALSE;
    }
    task->status = TASK_PENDING_DECODE;
    task->exit_code = 0;
    task->queued_for_run = false;
    task->decode_complete = false;
    app->task_count++;
    if (refresh_ui) {
        refresh_task_list(app);
    }
    return TRUE;
}

static BOOL add_task(AppState *app, const wchar_t *path) {
    return add_task_internal(app, path, TRUE, TRUE);
}

static void remove_task_at_index(AppState *app, size_t index) {
    if (!app || index >= app->task_count) {
        return;
    }
    free_task(&app->tasks[index]);
    for (size_t i = index + 1; i < app->task_count; ++i) {
        app->tasks[i - 1] = app->tasks[i];
    }
    app->task_count--;
    if (app->task_count < app->task_capacity) {
        ZeroMemory(&app->tasks[app->task_count], sizeof(TaskItem));
    }
}

static void remove_selected_tasks(AppState *app) {
    if (!app || app->worker_active) {
        return;
    }
    int index = get_selected_task_index(app);
    if (index < 0 || (size_t)index >= app->task_count) {
        return;
    }
    remove_task_at_index(app, (size_t)index);
    refresh_task_list(app);
}

static void clear_finished_tasks(AppState *app) {
    if (!app || app->worker_active) {
        return;
    }
    size_t write_index = 0;
    for (size_t i = 0; i < app->task_count; ++i) {
        if (!task_is_terminal(app->tasks[i].status)) {
            if (write_index != i) {
                app->tasks[write_index] = app->tasks[i];
            }
            write_index++;
        } else {
            free_task(&app->tasks[i]);
        }
    }
    app->task_count = write_index;
    refresh_task_list(app);
}

static wchar_t *bytes_to_wide(const char *data, size_t len) {
    if (!data) {
        return dup_wstr(L"");
    }
    int need = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data, (int)len, NULL, 0);
    UINT code_page = CP_UTF8;
    if (need <= 0) {
        code_page = CP_ACP;
        need = MultiByteToWideChar(code_page, 0, data, (int)len, NULL, 0);
    }
    if (need <= 0) {
        return dup_wstr(L"");
    }
    wchar_t *text = (wchar_t *)calloc((size_t)need + 1, sizeof(wchar_t));
    if (!text) {
        return NULL;
    }
    MultiByteToWideChar(code_page, code_page == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, data, (int)len, text, need);
    text[need] = L'\0';
    return text;
}

static BOOL buffer_reserve(ByteBuffer *buffer, size_t want) {
    if (want <= buffer->cap) {
        return TRUE;
    }
    size_t next_cap = buffer->cap ? buffer->cap * 2 : 256;
    while (next_cap < want) {
        next_cap *= 2;
    }
    char *next = (char *)realloc(buffer->data, next_cap);
    if (!next) {
        return FALSE;
    }
    buffer->data = next;
    buffer->cap = next_cap;
    return TRUE;
}

static void buffer_clear(ByteBuffer *buffer) {
    free(buffer->data);
    buffer->data = NULL;
    buffer->len = 0;
    buffer->cap = 0;
}

static void emit_line_from_buffer(ByteBuffer *buffer, bool with_newline) {
    size_t trim_len = buffer->len;
    while (trim_len > 0 && (buffer->data[trim_len - 1] == '\r' || buffer->data[trim_len - 1] == '\n')) {
        trim_len--;
    }
    wchar_t *line = bytes_to_wide(buffer->data, trim_len);
    if (!line) {
        buffer->len = 0;
        return;
    }
    size_t line_len = wcslen(line);
    size_t extra = with_newline ? 2 : 0;
    wchar_t *out = (wchar_t *)realloc(line, (line_len + extra + 1) * sizeof(wchar_t));
    if (!out) {
        free(line);
        buffer->len = 0;
        return;
    }
    if (with_newline) {
        out[line_len++] = L'\r';
        out[line_len++] = L'\n';
    }
    out[line_len] = L'\0';
    post_log_owned(out);
    buffer->len = 0;
}

static void consume_output_chunk(ByteBuffer *buffer, const char *data, size_t len) {
    size_t start = 0;
    for (size_t i = 0; i < len; ++i) {
        if (data[i] == '\n') {
            size_t segment = i + 1 - start;
            if (buffer_reserve(buffer, buffer->len + segment + 1)) {
                memcpy(buffer->data + buffer->len, data + start, segment);
                buffer->len += segment;
                buffer->data[buffer->len] = '\0';
                emit_line_from_buffer(buffer, true);
            }
            start = i + 1;
        }
    }
    if (start < len && buffer_reserve(buffer, buffer->len + (len - start) + 1)) {
        memcpy(buffer->data + buffer->len, data + start, len - start);
        buffer->len += len - start;
        buffer->data[buffer->len] = '\0';
    }
}

static void append_quoted_arg(wchar_t *dst, size_t dst_count, const wchar_t *arg) {
    size_t len = wcslen(dst);
    if (len + 1 < dst_count && len > 0) {
        dst[len++] = L' ';
        dst[len] = L'\0';
    }
    if (!arg) {
        return;
    }
    if (len + 1 < dst_count) {
        dst[len++] = L'"';
        dst[len] = L'\0';
    }
    const wchar_t *p = arg;
    while (*p && len + 2 < dst_count) {
        unsigned int slash_count = 0;
        while (*p == L'\\') {
            slash_count++;
            p++;
        }
        if (*p == L'"') {
            while (slash_count-- > 0 && len + 2 < dst_count) {
                dst[len++] = L'\\';
                dst[len++] = L'\\';
            }
            dst[len++] = L'\\';
            dst[len++] = L'"';
            p++;
            continue;
        }
        while (slash_count-- > 0 && len + 1 < dst_count) {
            dst[len++] = L'\\';
        }
        if (!*p) {
            break;
        }
        dst[len++] = *p++;
    }
    while (len > 0 && dst[len - 1] == L'\\' && len + 1 < dst_count) {
        dst[len++] = L'\\';
    }
    if (len + 1 < dst_count) {
        dst[len++] = L'"';
    }
    dst[len] = L'\0';
}

static void build_relative_command_line(
    const AppState *app,
    const wchar_t *entry_rel_path,
    const wchar_t *const *args,
    size_t arg_count,
    wchar_t *cmdline,
    size_t cmdline_count
) {
    wchar_t entry_path[4096];
    join_path(entry_path, sizeof(entry_path) / sizeof(entry_path[0]), app->repo_root, entry_rel_path);
    cmdline[0] = L'\0';
    append_quoted_arg(cmdline, cmdline_count, entry_path);
    for (size_t i = 0; i < arg_count; ++i) {
        append_quoted_arg(cmdline, cmdline_count, args[i]);
    }
}

static DWORD run_relative_command(
    const AppState *app,
    const wchar_t *title,
    const wchar_t *entry_rel_path,
    const wchar_t *const *args,
    size_t arg_count
) {
    wchar_t cmdline[32768];
    build_relative_command_line(app, entry_rel_path, args, arg_count, cmdline, sizeof(cmdline) / sizeof(cmdline[0]));
    post_logf(L"[运行:%ls] %ls\r\n", title, cmdline);

    SECURITY_ATTRIBUTES sa;
    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = NULL;
    HANDLE write_pipe = NULL;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
        post_logf(L"[错误:%ls] CreatePipe 失败: %lu\r\n", title, GetLastError());
        return 1;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;

    BOOL ok = CreateProcessW(
        NULL,
        cmdline,
        NULL,
        NULL,
        TRUE,
        CREATE_NO_WINDOW,
        NULL,
        app->repo_root,
        &si,
        &pi
    );
    CloseHandle(write_pipe);
    write_pipe = NULL;

    if (!ok) {
        post_logf(L"[错误:%ls] CreateProcess 失败: %lu\r\n", title, GetLastError());
        CloseHandle(read_pipe);
        return 1;
    }

    ByteBuffer line_buffer;
    ZeroMemory(&line_buffer, sizeof(line_buffer));
    char chunk[4096];
    DWORD bytes_read = 0;
    while (ReadFile(read_pipe, chunk, sizeof(chunk), &bytes_read, NULL) && bytes_read > 0) {
        consume_output_chunk(&line_buffer, chunk, (size_t)bytes_read);
    }
    if (line_buffer.len > 0) {
        emit_line_from_buffer(&line_buffer, true);
    }
    buffer_clear(&line_buffer);
    CloseHandle(read_pipe);

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    post_logf(L"[结束:%ls] rc=%lu\r\n\r\n", title, exit_code);
    return exit_code;
}

static BOOL ensure_dir_tree(const wchar_t *path) {
    int rc = SHCreateDirectoryExW(NULL, path, NULL);
    return rc == ERROR_SUCCESS || rc == ERROR_FILE_EXISTS || rc == ERROR_ALREADY_EXISTS;
}

static const wchar_t *preferred_open_dir(const AppState *app, size_t task_index, wchar_t *buffer, size_t buffer_count) {
    if (!app || task_index >= app->task_count || !buffer || buffer_count == 0) {
        return NULL;
    }

    join_path(buffer, buffer_count, app->tasks[task_index].output_dir, L"pack_recovered");
    DWORD attr = GetFileAttributesW(buffer);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
        return buffer;
    }
    return app->tasks[task_index].output_dir;
}

static bool has_case_insensitive_suffix(const wchar_t *path, const wchar_t *suffix) {
    size_t path_len = wcslen(path);
    size_t suffix_len = wcslen(suffix);
    if (path_len < suffix_len) {
        return false;
    }
    return _wcsicmp(path + path_len - suffix_len, suffix) == 0;
}

static BOOL claim_next_work_item(AppState *app, size_t *task_index, TaskStatus *claimed_status) {
    size_t decode_index = (size_t)-1;
    size_t post_index = (size_t)-1;
    bool prefer_decode = false;
    if (!app || !task_index || !claimed_status) {
        return FALSE;
    }
    EnterCriticalSection(&app->dispatch_lock);
    if (app->single_task_only) {
        TaskItem *task;
        size_t index = app->single_task_index;
        if (index >= app->task_count) {
            LeaveCriticalSection(&app->dispatch_lock);
            return FALSE;
        }
        task = &app->tasks[index];
        if (task->queued_for_run) {
            if (task->status == TASK_PENDING_POST) {
                task->status = TASK_RUNNING_POST;
                app->running_post_workers++;
                *task_index = index;
                *claimed_status = TASK_RUNNING_POST;
                LeaveCriticalSection(&app->dispatch_lock);
                return TRUE;
            }
            if (!app->stop_requested && task->status == TASK_PENDING_DECODE) {
                task->status = TASK_RUNNING_DECODE;
                app->running_decode_workers++;
                *task_index = index;
                *claimed_status = TASK_RUNNING_DECODE;
                LeaveCriticalSection(&app->dispatch_lock);
                return TRUE;
            }
        }
        LeaveCriticalSection(&app->dispatch_lock);
        return FALSE;
    }

    for (size_t i = 0; i < app->task_count; ++i) {
        TaskItem *task = &app->tasks[i];
        if (!task->queued_for_run) {
            continue;
        }
        if (task->status == TASK_PENDING_POST && post_index == (size_t)-1) {
            post_index = i;
        }
        if (!app->stop_requested && task->status == TASK_PENDING_DECODE && decode_index == (size_t)-1) {
            decode_index = i;
        }
    }

    prefer_decode = (app->running_decode_workers == 0 && decode_index != (size_t)-1);
    if (prefer_decode) {
        app->tasks[decode_index].status = TASK_RUNNING_DECODE;
        app->running_decode_workers++;
        *task_index = decode_index;
        *claimed_status = TASK_RUNNING_DECODE;
        LeaveCriticalSection(&app->dispatch_lock);
        return TRUE;
    }
    if (post_index != (size_t)-1) {
        app->tasks[post_index].status = TASK_RUNNING_POST;
        app->running_post_workers++;
        *task_index = post_index;
        *claimed_status = TASK_RUNNING_POST;
        LeaveCriticalSection(&app->dispatch_lock);
        return TRUE;
    }
    if (decode_index != (size_t)-1) {
        app->tasks[decode_index].status = TASK_RUNNING_DECODE;
        app->running_decode_workers++;
        *task_index = decode_index;
        *claimed_status = TASK_RUNNING_DECODE;
        LeaveCriticalSection(&app->dispatch_lock);
        return TRUE;
    }
    LeaveCriticalSection(&app->dispatch_lock);
    return FALSE;
}

static void finish_work_item(AppState *app, size_t task_index, TaskStatus claimed_status, DWORD exit_code) {
    if (!app || task_index >= app->task_count) {
        return;
    }
    EnterCriticalSection(&app->dispatch_lock);
    if (claimed_status == TASK_RUNNING_DECODE) {
        if (app->running_decode_workers > 0) {
            app->running_decode_workers--;
        }
        app->tasks[task_index].exit_code = exit_code;
        if (exit_code == 0) {
            app->tasks[task_index].decode_complete = true;
            app->tasks[task_index].status = TASK_PENDING_POST;
        } else {
            app->tasks[task_index].decode_complete = false;
            app->tasks[task_index].status = TASK_FAILED;
        }
    } else if (claimed_status == TASK_RUNNING_POST) {
        if (app->running_post_workers > 0) {
            app->running_post_workers--;
        }
        app->tasks[task_index].exit_code = exit_code;
        app->tasks[task_index].decode_complete = true;
        app->tasks[task_index].status = exit_code == 0 ? TASK_DONE : TASK_FAILED;
    }
    LeaveCriticalSection(&app->dispatch_lock);
}

static DWORD WINAPI worker_thread_main(LPVOID param) {
    AppState *app = (AppState *)param;
    for (;;) {
        size_t i = 0;
        TaskStatus claimed_status;
        if (!claim_next_work_item(app, &i, &claimed_status)) {
            break;
        }
        PostMessageW(app->hwnd, WM_APP_REFRESH, (WPARAM)(i + 1), 0);
        if (claimed_status == TASK_RUNNING_DECODE) {
            TaskItem *task = &app->tasks[i];
            DWORD exit_code = 1;
            post_logf(L"=== %ls ===\r\n", task->input_path);
            ensure_dir_tree(task->output_dir);
            if (!has_case_insensitive_suffix(task->input_path, L".ysm")) {
                post_logf(L"[错误] C 版可视化当前只支持 .ysm。\r\n");
                exit_code = 1;
            } else {
                const wchar_t *c_args[] = {
                    task->input_path,
                    task->output_dir,
                };
                exit_code = run_relative_command(
                    app,
                    L"C核心解码",
                    L"ysm-dec-c.exe",
                    c_args,
                    sizeof(c_args) / sizeof(c_args[0])
                );
            }
            finish_work_item(app, i, claimed_status, exit_code);
            PostMessageW(app->hwnd, WM_APP_REFRESH, (WPARAM)(i + 1), 0);
            continue;
        }
        if (claimed_status == TASK_RUNNING_POST) {
            TaskItem *task = &app->tasks[i];
            DWORD exit_code = 1;
            if (has_case_insensitive_suffix(task->input_path, L".ysm")) {
                const wchar_t *post_args[] = {
                    task->output_dir,
                };
                exit_code = run_relative_command(
                    app,
                    L"C后处理恢复",
                    L"ysm-post-c.exe",
                    post_args,
                    sizeof(post_args) / sizeof(post_args[0])
                );
            }
            finish_work_item(app, i, claimed_status, exit_code);
            PostMessageW(app->hwnd, WM_APP_REFRESH, (WPARAM)(i + 1), 0);

            if (exit_code == 0 && SendMessageW(app->auto_open_box, BM_GETCHECK, 0, 0) == BST_CHECKED) {
                wchar_t open_dir[4096];
                const wchar_t *target = preferred_open_dir(app, i, open_dir, sizeof(open_dir) / sizeof(open_dir[0]));
                if (target) {
                    ShellExecuteW(NULL, L"open", target, NULL, NULL, SW_SHOWNORMAL);
                }
            }
        }
    }
    if (InterlockedDecrement(&app->active_workers) == 0) {
        PostMessageW(app->hwnd, WM_APP_DONE, 0, 0);
    }
    return 0;
}

static void start_processing_internal(AppState *app, bool single_task_only, size_t task_index) {
    size_t requested_workers = 0;
    size_t run_total = 0;
    if (!app || app->worker_active) {
        return;
    }
    if (app->task_count == 0) {
        MessageBoxW(app->hwnd, L"请先添加至少一个 .ysm 文件。", L"YSM 解包可视化工具", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (single_task_only && task_index >= app->task_count) {
        MessageBoxW(app->hwnd, L"请先选中一条任务。", L"YSM 解包可视化工具", MB_OK | MB_ICONINFORMATION);
        return;
    }
    app->stop_requested = false;
    app->single_task_only = single_task_only;
    app->single_task_index = single_task_only ? task_index : (size_t)-1;
    run_total = prepare_tasks_for_run(app, single_task_only, task_index);
    if (run_total == 0) {
        app->single_task_only = false;
        app->single_task_index = (size_t)-1;
        MessageBoxW(app->hwnd, L"当前没有可处理的任务。", L"YSM 解包可视化工具", MB_OK | MB_ICONINFORMATION);
        return;
    }
    app->processing_started_ms = GetTickCount();
    app->processing_total = run_total;
    requested_workers = single_task_only ? 1 : parse_parallel_workers(app, TRUE);
    if (requested_workers == 0) {
        app->single_task_only = false;
        app->single_task_index = (size_t)-1;
        reset_run_selection(app);
        app->processing_started_ms = 0;
        app->processing_total = 0;
        return;
    }
    app->worker_threads = (HANDLE *)calloc(requested_workers, sizeof(HANDLE));
    if (!app->worker_threads) {
        app->single_task_only = false;
        app->single_task_index = (size_t)-1;
        MessageBoxW(app->hwnd, L"分配后台线程句柄失败。", L"YSM 解包可视化工具", MB_OK | MB_ICONERROR);
        return;
    }
    app->worker_active = true;
    app->parallel_workers = requested_workers;
    app->worker_thread_count = 0;
    app->active_workers = 0;
    app->running_decode_workers = 0;
    app->running_post_workers = 0;
    set_controls_enabled(app, FALSE);
    if (single_task_only) {
        set_status_text(app, L"处理中 0/1");
    } else {
        wchar_t status_text[128];
        _snwprintf(status_text, sizeof(status_text) / sizeof(status_text[0]), L"处理中 0/%zu  并行%zu", run_total, requested_workers);
        status_text[(sizeof(status_text) / sizeof(status_text[0])) - 1] = L'\0';
        set_status_text(app, status_text);
        post_logf(L"[队列] 启动并行处理，并行数=%zu\r\n", requested_workers);
        post_logf(L"[队列] 调度模式：解码/后处理流水线，总并行=%zu\r\n", requested_workers);
    }
    refresh_task_list(app);
    for (size_t i = 0; i < requested_workers; ++i) {
        HANDLE thread = CreateThread(NULL, 0, worker_thread_main, app, 0, NULL);
        if (!thread) {
            break;
        }
        app->worker_threads[app->worker_thread_count++] = thread;
        InterlockedIncrement(&app->active_workers);
    }
    if (app->worker_thread_count == 0) {
        app->worker_active = false;
        app->single_task_only = false;
        app->single_task_index = (size_t)-1;
        reset_run_selection(app);
        app->processing_started_ms = 0;
        app->processing_total = 0;
        close_worker_handles(app);
        set_controls_enabled(app, TRUE);
        set_status_text(app, L"创建后台线程失败");
        MessageBoxW(app->hwnd, L"创建后台线程失败。", L"YSM 解包可视化工具", MB_OK | MB_ICONERROR);
        return;
    }
    if (app->worker_thread_count < requested_workers) {
        post_logf(L"[提示] 仅成功创建 %zu/%zu 个工作线程，将按当前线程数运行。\r\n", app->worker_thread_count, requested_workers);
    }
}

static void start_processing(AppState *app) {
    start_processing_internal(app, false, (size_t)-1);
}

static void process_selected_task(AppState *app) {
    int index = get_selected_task_index(app);
    if (index < 0 || (size_t)index >= app->task_count) {
        MessageBoxW(app->hwnd, L"请先选中一条任务。", L"YSM 解包可视化工具", MB_OK | MB_ICONINFORMATION);
        return;
    }
    start_processing_internal(app, true, (size_t)index);
}

static void choose_output_dir(AppState *app) {
    BROWSEINFOW bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.hwndOwner = app->hwnd;
    bi.lpszTitle = L"选择输出根目录";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) {
        return;
    }
    wchar_t path[4096];
    if (SHGetPathFromIDListW(pidl, path)) {
        SetWindowTextW(app->output_edit, path);
    }
    CoTaskMemFree(pidl);
}

static void choose_input_files(AppState *app) {
    wchar_t buffer[65536];
    OPENFILENAMEW ofn;
    bool changed = false;
    ZeroMemory(&ofn, sizeof(ofn));
    ZeroMemory(buffer, sizeof(buffer));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app->hwnd;
    ofn.lpstrFilter = L"YSM 文件 (*.ysm)\0*.ysm\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = buffer;
    ofn.nMaxFile = (DWORD)(sizeof(buffer) / sizeof(buffer[0]));
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&ofn)) {
        return;
    }

    wchar_t *cursor = buffer;
    const wchar_t *directory = cursor;
    cursor += wcslen(cursor) + 1;
    if (*cursor == L'\0') {
        add_task(app, directory);
        return;
    }
    while (*cursor) {
        wchar_t full[4096];
        join_path(full, sizeof(full) / sizeof(full[0]), directory, cursor);
        if (add_task_internal(app, full, FALSE, TRUE)) {
            changed = true;
        }
        cursor += wcslen(cursor) + 1;
    }
    if (changed) {
        refresh_task_list(app);
    }
}

static void scan_drag_path_for_ysm(AppState *app, const wchar_t *path, size_t *added, size_t *skipped) {
    DWORD attr;
    if (!app || !path || !path[0]) {
        if (skipped) {
            (*skipped)++;
        }
        return;
    }
    attr = GetFileAttributesW(path);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        if (skipped) {
            (*skipped)++;
        }
        post_logf(L"[跳过] 无法访问: %ls\r\n", path);
        return;
    }
    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        wchar_t pattern[4096];
        WIN32_FIND_DATAW find_data;
        HANDLE find_handle;
        join_path(pattern, sizeof(pattern) / sizeof(pattern[0]), path, L"*");
        find_handle = FindFirstFileExW(
            pattern,
            FindExInfoBasic,
            &find_data,
            FindExSearchNameMatch,
            NULL,
            FIND_FIRST_EX_LARGE_FETCH
        );
        if (find_handle == INVALID_HANDLE_VALUE) {
            if (skipped) {
                (*skipped)++;
            }
            post_logf(L"[跳过] 无法扫描目录: %ls\r\n", path);
            return;
        }
        do {
            wchar_t child[4096];
            if (wcscmp(find_data.cFileName, L".") == 0 || wcscmp(find_data.cFileName, L"..") == 0) {
                continue;
            }
            join_path(child, sizeof(child) / sizeof(child[0]), path, find_data.cFileName);
            scan_drag_path_for_ysm(app, child, added, skipped);
        } while (FindNextFileW(find_handle, &find_data));
        FindClose(find_handle);
        return;
    }
    if (!has_case_insensitive_suffix(path, L".ysm")) {
        if (skipped) {
            (*skipped)++;
        }
        return;
    }
    {
        size_t before = app->task_count;
        if (add_task_internal(app, path, FALSE, FALSE)) {
            if (app->task_count > before) {
                if (added) {
                    (*added)++;
                }
            }
        } else if (skipped) {
            (*skipped)++;
        }
    }
}

static void handle_dropped_files(AppState *app, HDROP drop) {
    if (!app || !drop) {
        return;
    }
    if (app->worker_active) {
        DragFinish(drop);
        MessageBoxW(app->hwnd, L"当前正在处理任务，请等待完成后再拖入文件或文件夹。", L"YSM 解包可视化工具", MB_OK | MB_ICONINFORMATION);
        return;
    }
    UINT count = DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0);
    size_t added = 0;
    size_t skipped = 0;
    for (UINT i = 0; i < count; ++i) {
        UINT need = DragQueryFileW(drop, i, NULL, 0);
        wchar_t *path = (wchar_t *)calloc((size_t)need + 1, sizeof(wchar_t));
        if (!path) {
            skipped++;
            continue;
        }
        DragQueryFileW(drop, i, path, need + 1);
        scan_drag_path_for_ysm(app, path, &added, &skipped);
        free(path);
    }
    DragFinish(drop);
    refresh_task_list(app);
    post_logf(L"[拖入] 新增 %zu 个任务，跳过 %zu 个项目。\r\n", added, skipped);
}

static void open_selected_output(AppState *app) {
    int index = get_selected_task_index(app);
    if (index < 0 || (size_t)index >= app->task_count) {
        MessageBoxW(app->hwnd, L"请先选中一条任务。", L"YSM 解包可视化工具", MB_OK | MB_ICONINFORMATION);
        return;
    }
    wchar_t open_dir[4096];
    const wchar_t *target = preferred_open_dir(app, (size_t)index, open_dir, sizeof(open_dir) / sizeof(open_dir[0]));
    if (target) {
        ShellExecuteW(NULL, L"open", target, NULL, NULL, SW_SHOWNORMAL);
    }
}

static int select_task_for_context_menu(AppState *app, LPARAM lparam) {
    if (!app || !app->tasks_view) {
        return -1;
    }
    if (GET_X_LPARAM(lparam) == -1 && GET_Y_LPARAM(lparam) == -1) {
        return get_selected_task_index(app);
    }

    POINT pt = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
    ScreenToClient(app->tasks_view, &pt);

    LVHITTESTINFO hit;
    ZeroMemory(&hit, sizeof(hit));
    hit.pt = pt;
    int index = ListView_HitTest(app->tasks_view, &hit);
    if (index >= 0) {
        ListView_SetItemState(app->tasks_view, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_SetItemState(app->tasks_view, index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(app->tasks_view, index, FALSE);
        SetFocus(app->tasks_view);
    }
    return index;
}

static void show_task_context_menu(AppState *app, LPARAM lparam) {
    int index = select_task_for_context_menu(app, lparam);
    if (index < 0 || (size_t)index >= app->task_count) {
        return;
    }

    POINT pt;
    if (GET_X_LPARAM(lparam) == -1 && GET_Y_LPARAM(lparam) == -1) {
        RECT rc;
        ListView_GetItemRect(app->tasks_view, index, &rc, LVIR_BOUNDS);
        pt.x = rc.left;
        pt.y = rc.bottom;
        ClientToScreen(app->tasks_view, &pt);
    } else {
        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
    }

    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }
    AppendMenuW(menu, MF_STRING | (app->worker_active ? MF_GRAYED : 0), IDC_PROCESS_SELECTED, L"处理该项目");
    AppendMenuW(menu, MF_STRING | (app->worker_active ? MF_GRAYED : 0), IDC_REMOVE_TASK_CONTEXT, L"移除该项目");
    AppendMenuW(menu, MF_STRING, IDC_OPEN_OUTPUT_CONTEXT, L"打开该项目输出目录");
    TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_RIGHTBUTTON, pt.x, pt.y, 0, app->hwnd, NULL);
    DestroyMenu(menu);
}

static void layout_controls(AppState *app) {
    RECT rc;
    GetClientRect(app->hwnd, &rc);
    int width = rc.right - rc.left;
    int height = rc.bottom - rc.top;
    int margin = 10;
    int row_h = 28;
    int button_w = 110;
    int small_gap = 8;
    int parallel_label_w = 52;
    int parallel_edit_w = 56;
    int auto_open_w = 220;
    int progress_h = 20;
    int progress_text_w = 260;

    int x = margin;
    int y = margin;
    MoveWindow(app->output_edit, x + 110, y, width - (margin * 2) - 110 - button_w - small_gap, row_h, TRUE);
    MoveWindow(app->browse_button, width - margin - button_w, y, button_w, row_h, TRUE);

    y += row_h + small_gap;
    MoveWindow(app->add_button, x, y, button_w, row_h, TRUE);
    MoveWindow(app->remove_button, x + button_w + small_gap, y, button_w + 20, row_h, TRUE);
    MoveWindow(app->clear_button, x + 2 * (button_w + small_gap) + 20, y, button_w + 20, row_h, TRUE);
    MoveWindow(app->start_button, x + 3 * (button_w + small_gap) + 40, y, button_w, row_h, TRUE);
    MoveWindow(app->open_button, width - margin - button_w, y, button_w, row_h, TRUE);
    MoveWindow(app->auto_open_box, width - margin - button_w - small_gap - auto_open_w, y + 4, auto_open_w, row_h, TRUE);
    MoveWindow(app->parallel_edit, width - margin - button_w - small_gap - auto_open_w - small_gap - parallel_edit_w, y, parallel_edit_w, row_h, TRUE);
    MoveWindow(app->parallel_label, width - margin - button_w - small_gap - auto_open_w - small_gap - parallel_edit_w - parallel_label_w - 6, y + 4, parallel_label_w, row_h, TRUE);

    y += row_h + small_gap;
    int remaining_h = height - y - margin - 24;
    int list_h = (remaining_h - progress_h - small_gap * 2) / 2;
    if (list_h < 160) {
        list_h = 160;
    }
    MoveWindow(app->tasks_view, margin, y, width - margin * 2, list_h, TRUE);
    y += list_h + small_gap;
    MoveWindow(app->progress_bar, margin, y, width - margin * 2 - progress_text_w - small_gap, progress_h, TRUE);
    MoveWindow(app->progress_text, width - margin - progress_text_w, y + 2, progress_text_w, progress_h, TRUE);
    y += progress_h + small_gap;
    MoveWindow(app->log_edit, margin, y, width - margin * 2, height - y - margin - 24, TRUE);
    MoveWindow(app->status_label, margin, height - margin - 20, width - margin * 2, 20, TRUE);
}

static void init_list_columns(HWND list) {
    LVCOLUMNW column;
    ZeroMemory(&column, sizeof(column));
    column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;

    column.pszText = L"状态";
    column.cx = 110;
    column.iSubItem = 0;
    ListView_InsertColumn(list, 0, &column);

    column.pszText = L"输入文件";
    column.cx = 460;
    column.iSubItem = 1;
    ListView_InsertColumn(list, 1, &column);

    column.pszText = L"输出目录";
    column.cx = 560;
    column.iSubItem = 2;
    ListView_InsertColumn(list, 2, &column);
}

static BOOL init_ui(AppState *app) {
    NONCLIENTMETRICSW metrics;
    ZeroMemory(&metrics, sizeof(metrics));
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
    app->ui_font = CreateFontIndirectW(&metrics.lfMessageFont);

    LOGFONTW mono;
    ZeroMemory(&mono, sizeof(mono));
    mono.lfHeight = -15;
    mono.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
    wcscpy(mono.lfFaceName, L"Consolas");
    app->mono_font = CreateFontIndirectW(&mono);

    app->output_label = CreateWindowExW(
        0,
        L"STATIC",
        L"输出根目录",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        10,
        10,
        96,
        24,
        app->hwnd,
        NULL,
        NULL,
        NULL
    );
    app->output_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", NULL, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, app->hwnd, (HMENU)IDC_OUTPUT_EDIT, NULL, NULL);
    app->browse_button = CreateWindowExW(0, L"BUTTON", L"浏览...", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, app->hwnd, (HMENU)IDC_BROWSE_OUTPUT, NULL, NULL);
    app->parallel_label = CreateWindowExW(0, L"STATIC", L"并行数", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE, 0, 0, 0, 0, app->hwnd, NULL, NULL, NULL);
    app->parallel_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"8", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_NUMBER, 0, 0, 0, 0, app->hwnd, (HMENU)IDC_PARALLEL_EDIT, NULL, NULL);
    app->add_button = CreateWindowExW(0, L"BUTTON", L"添加文件", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, app->hwnd, (HMENU)IDC_ADD_FILES, NULL, NULL);
    app->remove_button = CreateWindowExW(0, L"BUTTON", L"移除选中", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, app->hwnd, (HMENU)IDC_REMOVE_SELECTED, NULL, NULL);
    app->clear_button = CreateWindowExW(0, L"BUTTON", L"清空已完成", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, app->hwnd, (HMENU)IDC_CLEAR_FINISHED, NULL, NULL);
    app->start_button = CreateWindowExW(0, L"BUTTON", L"开始处理", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 0, 0, 0, 0, app->hwnd, (HMENU)IDC_START, NULL, NULL);
    app->open_button = CreateWindowExW(0, L"BUTTON", L"打开输出目录", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, app->hwnd, (HMENU)IDC_OPEN_OUTPUT, NULL, NULL);
    app->auto_open_box = CreateWindowExW(0, L"BUTTON", L"成功后自动打开输出目录", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 0, 0, 0, 0, app->hwnd, (HMENU)IDC_AUTO_OPEN, NULL, NULL);

    app->tasks_view = CreateWindowExW(
        WS_EX_CLIENTEDGE,
        WC_LISTVIEWW,
        NULL,
        WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        0, 0, 0, 0,
        app->hwnd,
        (HMENU)IDC_TASKS,
        NULL,
        NULL
    );
    app->progress_bar = CreateWindowExW(
        0,
        PROGRESS_CLASSW,
        NULL,
        WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0,
        app->hwnd,
        NULL,
        NULL,
        NULL
    );
    app->progress_text = CreateWindowExW(
        0,
        L"STATIC",
        L"",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        0, 0, 0, 0,
        app->hwnd,
        NULL,
        NULL,
        NULL
    );
    app->log_edit = CreateWindowExW(
        WS_EX_CLIENTEDGE,
        L"EDIT",
        NULL,
        WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL | WS_HSCROLL,
        0, 0, 0, 0,
        app->hwnd,
        (HMENU)IDC_LOG,
        NULL,
        NULL
    );
    app->status_label = CreateWindowExW(0, L"STATIC", L"就绪", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, app->hwnd, (HMENU)IDC_STATUS, NULL, NULL);

    if (!app->output_edit || !app->tasks_view || !app->progress_bar || !app->progress_text || !app->log_edit) {
        return FALSE;
    }

    HWND controls[] = {
        app->output_label, app->output_edit, app->browse_button, app->parallel_label, app->parallel_edit,
        app->add_button, app->remove_button, app->clear_button,
        app->start_button, app->open_button, app->auto_open_box, app->tasks_view, app->progress_text, app->log_edit, app->status_label
    };
    for (size_t i = 0; i < sizeof(controls) / sizeof(controls[0]); ++i) {
        SendMessageW(controls[i], WM_SETFONT, (WPARAM)app->ui_font, TRUE);
    }
    SendMessageW(app->log_edit, WM_SETFONT, (WPARAM)app->mono_font, TRUE);
    SendMessageW(app->log_edit, EM_LIMITTEXT, 8 * 1024 * 1024, 0);
    SendMessageW(app->progress_bar, PBM_SETRANGE32, 0, 1);
    SendMessageW(app->progress_bar, PBM_SETPOS, 0, 0);

    ListView_SetExtendedListViewStyle(app->tasks_view, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
    init_list_columns(app->tasks_view);
    return TRUE;
}

static void destroy_app(AppState *app) {
    if (!app) {
        return;
    }
    close_worker_handles(app);
    for (size_t i = 0; i < app->task_count; ++i) {
        free_task(&app->tasks[i]);
    }
    free(app->tasks);
    app->tasks = NULL;
    if (app->dispatch_lock_ready) {
        DeleteCriticalSection(&app->dispatch_lock);
        app->dispatch_lock_ready = false;
    }
    if (app->log_lock_ready) {
        DeleteCriticalSection(&app->log_lock);
        app->log_lock_ready = false;
    }
    free(app->pending_log_text);
    app->pending_log_text = NULL;
    app->pending_log_len = 0;
    app->pending_log_cap = 0;
    if (app->ui_font) {
        DeleteObject(app->ui_font);
    }
    if (app->mono_font) {
        DeleteObject(app->mono_font);
    }
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    AppState *app = (AppState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (message) {
        case WM_NCCREATE: {
            CREATESTRUCTW *create = (CREATESTRUCTW *)lparam;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)create->lpCreateParams);
            return TRUE;
        }
        case WM_CREATE:
            return 0;
        case WM_SIZE:
            if (app) {
                layout_controls(app);
            }
            return 0;
        case WM_CTLCOLORSTATIC:
            if (app) {
                HDC dc = (HDC)wparam;
                HWND control = (HWND)lparam;
                if (control == app->output_label || control == app->status_label) {
                    SetBkMode(dc, TRANSPARENT);
                    SetTextColor(dc, control == app->output_label ? RGB(55, 55, 55) : RGB(80, 80, 80));
                    return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
                }
            }
            break;
        case WM_DROPFILES:
            if (app) {
                handle_dropped_files(app, (HDROP)wparam);
            } else {
                DragFinish((HDROP)wparam);
            }
            return 0;
        case WM_COMMAND:
            if (!app) {
                return 0;
            }
            switch (LOWORD(wparam)) {
                case IDC_BROWSE_OUTPUT:
                    choose_output_dir(app);
                    return 0;
                case IDC_ADD_FILES:
                    choose_input_files(app);
                    return 0;
                case IDC_REMOVE_SELECTED:
                    remove_selected_tasks(app);
                    return 0;
                case IDC_CLEAR_FINISHED:
                    clear_finished_tasks(app);
                    return 0;
                case IDC_START:
                    start_processing(app);
                    return 0;
                case IDC_OPEN_OUTPUT:
                    open_selected_output(app);
                    return 0;
                case IDC_PROCESS_SELECTED:
                    process_selected_task(app);
                    return 0;
                case IDC_REMOVE_TASK_CONTEXT:
                    remove_selected_tasks(app);
                    return 0;
                case IDC_OPEN_OUTPUT_CONTEXT:
                    open_selected_output(app);
                    return 0;
                default:
                    break;
            }
            break;
        case WM_NOTIFY:
            if (app) {
                NMHDR *hdr = (NMHDR *)lparam;
                if (hdr && hdr->hwndFrom == app->tasks_view && hdr->code == NM_DBLCLK) {
                    process_selected_task(app);
                    return 0;
                }
            }
            break;
        case WM_CONTEXTMENU:
            if (app && (HWND)wparam == app->tasks_view) {
                show_task_context_menu(app, lparam);
                return 0;
            }
            break;
        case WM_APP_LOG:
            if (app) {
                for (;;) {
                    wchar_t *text = take_pending_log_text(app);
                    bool need_more = false;
                    InterlockedExchange(&app->log_flush_posted, 0);
                    if (text) {
                        append_log_text(app, text);
                        free(text);
                    }
                    EnterCriticalSection(&app->log_lock);
                    need_more = app->pending_log_len > 0;
                    LeaveCriticalSection(&app->log_lock);
                    if (!need_more || InterlockedExchange(&app->log_flush_posted, 1) != 0) {
                        break;
                    }
                }
            }
            return 0;
        case WM_APP_REFRESH:
            if (app) {
                if (wparam != 0) {
                    size_t task_index = (size_t)wparam - 1;
                    if (task_index < app->task_count) {
                        update_task_row(app, task_index);
                    }
                    update_progress_bar(app);
                } else {
                    refresh_task_list(app);
                }
            }
            return 0;
        case WM_APP_DONE:
            if (app) {
                wchar_t status_text[160];
                wchar_t elapsed_text[32];
                wchar_t progress_text[96];
                ProgressStats stats;
                ULONGLONG elapsed_seconds = 0;
                collect_progress_stats(app, &stats);
                if (app->processing_started_ms != 0) {
                    elapsed_seconds = (GetTickCount() - app->processing_started_ms) / 1000;
                }
                format_duration_brief(elapsed_seconds, elapsed_text, sizeof(elapsed_text) / sizeof(elapsed_text[0]));
                app->worker_active = false;
                close_worker_handles(app);
                app->single_task_only = false;
                app->single_task_index = (size_t)-1;
                set_controls_enabled(app, TRUE);
                _snwprintf(
                    status_text,
                    sizeof(status_text) / sizeof(status_text[0]),
                    app->stop_requested ? L"已停止 %zu/%zu  用时%ls" : L"已完成 %zu/%zu  用时%ls",
                    stats.finished_tasks,
                    stats.total_tasks,
                    elapsed_text
                );
                status_text[(sizeof(status_text) / sizeof(status_text[0])) - 1] = L'\0';
                set_status_text(app, status_text);
                _snwprintf(
                    progress_text,
                    sizeof(progress_text) / sizeof(progress_text[0]),
                    app->stop_requested ? L"完成%zu/%zu  已解码%zu/%zu  已停止  用时%ls" : L"完成%zu/%zu  已解码%zu/%zu  已完成  用时%ls",
                    stats.finished_tasks,
                    stats.total_tasks,
                    stats.decoded_tasks,
                    stats.total_tasks,
                    elapsed_text
                );
                progress_text[(sizeof(progress_text) / sizeof(progress_text[0])) - 1] = L'\0';
                if (app->progress_text) {
                    SetWindowTextW(app->progress_text, progress_text);
                }
                append_log_text(app, app->stop_requested ? L"=== 队列已停止 ===\r\n" : L"=== 队列已完成 ===\r\n");
                reset_run_selection(app);
                app->processing_started_ms = 0;
                app->processing_total = 0;
                if (app->exit_when_done) {
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                }
            }
            return 0;
        case WM_DESTROY:
            DragAcceptFiles(hwnd, FALSE);
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

static void seed_repo_root(AppState *app) {
    GetModuleFileNameW(NULL, app->repo_root, (DWORD)(sizeof(app->repo_root) / sizeof(app->repo_root[0])));
    wchar_t *slash = wcsrchr(app->repo_root, L'\\');
    if (slash) {
        *slash = L'\0';
    }
}

static void parse_command_line(AppState *app, int argc, wchar_t **argv, bool *auto_start) {
    *auto_start = false;
    wchar_t output_root[4096];
    wchar_t parallel_text[32] = L"8";
    bool changed = false;
    join_path(output_root, sizeof(output_root) / sizeof(output_root[0]), app->repo_root, L"unpacked_generic");
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], L"--output-root") == 0 && i + 1 < argc) {
            _snwprintf(output_root, sizeof(output_root) / sizeof(output_root[0]), L"%ls", argv[++i]);
            output_root[(sizeof(output_root) / sizeof(output_root[0])) - 1] = L'\0';
            continue;
        }
        if (_wcsicmp(argv[i], L"--parallel") == 0 && i + 1 < argc) {
            _snwprintf(parallel_text, sizeof(parallel_text) / sizeof(parallel_text[0]), L"%ls", argv[++i]);
            parallel_text[(sizeof(parallel_text) / sizeof(parallel_text[0])) - 1] = L'\0';
            continue;
        }
        if (_wcsicmp(argv[i], L"--auto-start") == 0) {
            *auto_start = true;
            continue;
        }
        if (_wcsicmp(argv[i], L"--exit-when-done") == 0) {
            app->exit_when_done = true;
            continue;
        }
    }
    SetWindowTextW(app->output_edit, output_root);
    SetWindowTextW(app->parallel_edit, parallel_text);

    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], L"--auto-start") == 0 || _wcsicmp(argv[i], L"--exit-when-done") == 0) {
            continue;
        }
        if (_wcsicmp(argv[i], L"--output-root") == 0 && i + 1 < argc) {
            i++;
            continue;
        }
        if (_wcsicmp(argv[i], L"--parallel") == 0 && i + 1 < argc) {
            i++;
            continue;
        }
        if (add_task_internal(app, argv[i], FALSE, TRUE)) {
            changed = true;
        }
    }
    if (changed) {
        refresh_task_list(app);
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE prev_instance, PWSTR cmd_line, int show_cmd) {
    (void)prev_instance;
    (void)cmd_line;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    INITCOMMONCONTROLSEX icex;
    ZeroMemory(&icex, sizeof(icex));
    icex.dwSize = sizeof(icex);
    icex.dwICC = ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS;
    InitCommonControlsEx(&icex);

    AppState app;
    ZeroMemory(&app, sizeof(app));
    app.single_task_index = (size_t)-1;
    InitializeCriticalSection(&app.dispatch_lock);
    app.dispatch_lock_ready = true;
    InitializeCriticalSection(&app.log_lock);
    app.log_lock_ready = true;
    g_app = &app;
    seed_repo_root(&app);

    HICON large_icon = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
    HICON small_icon = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    if (!large_icon) {
        large_icon = LoadIconW(NULL, IDI_APPLICATION);
    }
    if (!small_icon) {
        small_icon = LoadIconW(NULL, IDI_APPLICATION);
    }

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.lpszClassName = L"YsmDecGuiWindow";
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = large_icon;
    wc.hIconSm = small_icon;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        wc.lpszClassName,
        L"YSM C 解包恢复工具",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        1280,
        820,
        NULL,
        NULL,
        instance,
        &app
    );
    if (!hwnd) {
        CoUninitialize();
        return 1;
    }
    app.hwnd = hwnd;
    SetWindowTextW(hwnd, L"YSM C 解包恢复工具");
    if (!init_ui(&app)) {
        DestroyWindow(hwnd);
        CoUninitialize();
        return 1;
    }
    set_controls_enabled(&app, TRUE);
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool auto_start = false;
    if (argv) {
        parse_command_line(&app, argc, argv, &auto_start);
        LocalFree(argv);
    } else {
        wchar_t output_root[4096];
        join_path(output_root, sizeof(output_root) / sizeof(output_root[0]), app.repo_root, L"unpacked_generic");
        SetWindowTextW(app.output_edit, output_root);
    }

    ShowWindow(hwnd, show_cmd ? show_cmd : SW_SHOWDEFAULT);
    UpdateWindow(hwnd);
    layout_controls(&app);
    refresh_task_list(&app);
    if (auto_start && app.task_count > 0) {
        start_processing(&app);
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    destroy_app(&app);
    CoUninitialize();
    return (int)msg.wParam;
}
