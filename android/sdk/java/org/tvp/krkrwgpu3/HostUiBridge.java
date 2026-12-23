package org.tvp.krkrwgpu3;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;

import java.util.ArrayList;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Request-based host UI bridge used by KRKRActivity and the Android SDK host.
 * All public methods may be called from any thread; dialogs are created and
 * shown on the Activity UI thread. Every request completes exactly once with
 * its request id, and late or duplicate callbacks are rejected.
 */
public final class HostUiBridge {
    private static final String TAG = "HostUiBridge";
    private static final int KIND_INPUT = 0;
    private static final int KIND_MESSAGE = 1;
    private static final int KIND_MENU = 2;
    private static final int KIND_FILE = 3;
    private static final int FILE_REQUEST_BASE = 0x5500;
    private static final int FILE_REQUEST_MAX = 0x7FFF;
    private static final int FILE_REQUEST_MASK = 0x0FFF;

    private static final ConcurrentHashMap<Long, RequestState> requests = new ConcurrentHashMap<>();
    private static final ConcurrentHashMap<Integer, Long> fileRequests = new ConcurrentHashMap<>();
    private static final Handler mainHandler = new Handler(Looper.getMainLooper());

    private static final class RequestState {
        final int kind;
        final AtomicBoolean completed = new AtomicBoolean(false);
        volatile AlertDialog dialog;
        volatile int requestCode = -1;

        RequestState(int kind) {
            this.kind = kind;
        }
    }

    private HostUiBridge() {
    }

    private static native void nativeOnUiResult(long request, int kind, int code, String text);

    private static RequestState register(long request, int kind) {
        final RequestState state = new RequestState(kind);
        requests.put(request, state);
        return state;
    }

    private static boolean canShow(Activity act) {
        return act != null && !act.isFinishing() && !act.isDestroyed();
    }

    private static String buttonLabel(String[] buttons, int index, String fallback) {
        if (buttons != null && index >= 0 && index < buttons.length && buttons[index] != null)
            return buttons[index];
        return fallback;
    }

    private static void finish(long request, RequestState state, int code, String text) {
        if (state == null || !state.completed.compareAndSet(false, true))
            return;
        requests.remove(request, state);
        final int requestCode = state.requestCode;
        if (requestCode >= 0)
            fileRequests.remove(requestCode, request);
        final AlertDialog dialog = state.dialog;
        state.dialog = null;
        if (dialog != null) {
            final Runnable dismiss = () -> {
                try {
                    if (dialog.isShowing())
                        dialog.dismiss();
                } catch (RuntimeException ignored) {
                }
            };
            if (Looper.myLooper() == Looper.getMainLooper())
                dismiss.run();
            else
                mainHandler.post(dismiss);
        }
        Log.i(TAG, "finish request=" + request + " kind=" + state.kind + " code=" + code);
        try {
            nativeOnUiResult(request, state.kind, code, text == null ? "" : text);
        } catch (UnsatisfiedLinkError legacy) {
            // Legacy kernel without the request-based HostUiBridge native symbol.
        }
    }

    /** Shows an input dialog. Positive button -> code 0 + text, negative/cancel -> -1. */
    public static void showInputBox(final Activity act, final long request, final String title,
                                    final String prompt, final String text,
                                    final String[] buttons) {
        final RequestState state = register(request, KIND_INPUT);
        if (!canShow(act)) {
            finish(request, state, -1, "");
            return;
        }
        act.runOnUiThread(() -> {
            if (state.completed.get())
                return;
            if (!canShow(act)) {
                finish(request, state, -1, "");
                return;
            }
            try {
                final EditText edit = new EditText(act);
                edit.setText(text == null ? "" : text);
                edit.setSelection(edit.getText().length());
                final String[] labels = (buttons == null || buttons.length == 0)
                        ? new String[] {"确定", "取消"} : buttons;
                final String negative = labels.length >= 2
                        ? buttonLabel(labels, 1, "Cancel") : "Cancel";
                AlertDialog.Builder builder = new AlertDialog.Builder(act)
                        .setTitle(title == null ? "" : title)
                        .setMessage(prompt == null ? "" : prompt)
                        .setView(edit)
                        .setCancelable(true)
                        .setPositiveButton(buttonLabel(labels, 0, "OK"),
                                (d, which) -> finish(request, state, 0, edit.getText().toString()))
                        .setNegativeButton(negative,
                                (d, which) -> finish(request, state, -1, ""));
                final AlertDialog dialog = builder.create();
                dialog.setOnCancelListener(d -> finish(request, state, -1, ""));
                dialog.setOnDismissListener(d -> finish(request, state, -1, ""));
                state.dialog = dialog;
                if (state.completed.get())
                    return;
                dialog.show();
                edit.requestFocus();
                InputMethodManager imm = (InputMethodManager) act.getSystemService(
                        Context.INPUT_METHOD_SERVICE);
                if (imm != null)
                    imm.showSoftInput(edit, InputMethodManager.SHOW_IMPLICIT);
            } catch (RuntimeException failure) {
                Log.e(TAG, "showInputBox failed", failure);
                finish(request, state, -1, "");
            }
        });
    }

    /** Shows a message dialog. Button click returns its original index, cancel/dismiss -1. */
    public static void showMessageBox(final Activity act, final long request, final String title,
                                      final String text, final String[] buttons) {
        final RequestState state = register(request, KIND_MESSAGE);
        if (!canShow(act)) {
            finish(request, state, -1, "");
            return;
        }
        act.runOnUiThread(() -> {
            if (state.completed.get())
                return;
            if (!canShow(act)) {
                finish(request, state, -1, "");
                return;
            }
            try {
                final String[] labels = (buttons == null || buttons.length == 0)
                        ? new String[] {"确定"} : buttons;
                AlertDialog.Builder builder = new AlertDialog.Builder(act)
                        .setTitle(title == null ? "" : title)
                        .setMessage(text == null ? "" : text)
                        .setCancelable(true);
                if (labels.length == 1) {
                    builder.setPositiveButton(buttonLabel(labels, 0, "确定"),
                            (d, which) -> finish(request, state, 0, ""));
                } else if (labels.length == 2) {
                    builder.setPositiveButton(buttonLabel(labels, 0, "OK"),
                            (d, which) -> finish(request, state, 0, ""));
                    builder.setNegativeButton(buttonLabel(labels, 1, "Cancel"),
                            (d, which) -> finish(request, state, 1, ""));
                } else if (labels.length == 3) {
                    builder.setPositiveButton(buttonLabel(labels, 0, "OK"),
                            (d, which) -> finish(request, state, 0, ""));
                    builder.setNeutralButton(buttonLabel(labels, 1, ""),
                            (d, which) -> finish(request, state, 1, ""));
                    builder.setNegativeButton(buttonLabel(labels, 2, "Cancel"),
                            (d, which) -> finish(request, state, 2, ""));
                } else {
                    builder.setItems(labels, (d, which) -> finish(request, state, which, ""));
                }
                final AlertDialog dialog = builder.create();
                dialog.setOnCancelListener(d -> finish(request, state, -1, ""));
                dialog.setOnDismissListener(d -> finish(request, state, -1, ""));
                state.dialog = dialog;
                if (state.completed.get())
                    return;
                dialog.show();
            } catch (RuntimeException failure) {
                Log.e(TAG, "showMessageBox failed", failure);
                finish(request, state, -1, "");
            }
        });
    }

    /**
     * Shows a menu dialog. types: 0 NORMAL, 1 CHECKBOX ([x] / [ ] prefix),
     * 2 SUBMENU (title + " ▸"), 3 SEPARATOR (skipped). The clicked item returns
     * its original index in the captions array; cancel/dismiss returns -1.
     */
    public static void showMenu(final Activity act, final long request, final int x, final int y,
                                final String[] captions, final int[] types,
                                final boolean[] checked) {
        final RequestState state = register(request, KIND_MENU);
        if (!canShow(act)) {
            finish(request, state, -1, "");
            return;
        }
        act.runOnUiThread(() -> {
            if (state.completed.get())
                return;
            if (!canShow(act)) {
                finish(request, state, -1, "");
                return;
            }
            try {
                final String[] source = captions == null ? new String[0] : captions;
                final ArrayList<String> labelList = new ArrayList<>();
                final ArrayList<Integer> indexList = new ArrayList<>();
                for (int i = 0; i < source.length; ++i) {
                    final String caption = source[i] == null ? "" : source[i];
                    final int type = (types != null && i < types.length) ? types[i] : 0;
                    final boolean isChecked = checked != null && i < checked.length && checked[i];
                    if (type == 3)
                        continue; // SEPARATOR: skipped and not clickable
                    final String label;
                    if (type == 2)
                        label = caption + " ▸";
                    else if (type == 1)
                        label = (isChecked ? "[x] " : "[ ] ") + caption;
                    else
                        label = caption;
                    labelList.add(label);
                    indexList.add(i);
                }
                final String[] labels = labelList.toArray(new String[0]);
                final int[] originIndex = new int[indexList.size()];
                for (int i = 0; i < originIndex.length; ++i)
                    originIndex[i] = indexList.get(i);
                AlertDialog.Builder builder = new AlertDialog.Builder(act)
                        .setCancelable(true)
                        .setItems(labels, (d, which) -> {
                            if (which < 0 || which >= originIndex.length)
                                return;
                            finish(request, state, originIndex[which], "");
                        });
                final AlertDialog dialog = builder.create();
                dialog.setOnCancelListener(d -> finish(request, state, -1, ""));
                dialog.setOnDismissListener(d -> finish(request, state, -1, ""));
                state.dialog = dialog;
                if (state.completed.get())
                    return;
                dialog.show();
            } catch (RuntimeException failure) {
                Log.e(TAG, "showMenu failed", failure);
                finish(request, state, -1, "");
            }
        });
    }

    /**
     * Shows a SAF file or directory picker. mode 0 = open document, 1 = create
     * document, 2 = open document tree. The result is completed from
     * onActivityResult with code 0 and the URI string, or -1 on cancel.
     */
    public static void showFileDialog(final Activity act, final long request, final int mode,
                                      final String title, final String initial) {
        final RequestState state = register(request, KIND_FILE);
        if (!canShow(act)) {
            finish(request, state, -1, "");
            return;
        }
        act.runOnUiThread(() -> {
            if (state.completed.get())
                return;
            if (!canShow(act)) {
                finish(request, state, -1, "");
                return;
            }
            int requestCode = -1;
            try {
                synchronized (fileRequests) {
                    requestCode = allocateFileRequestCode(request);
                    fileRequests.put(requestCode, request);
                }
                state.requestCode = requestCode;
                if (state.completed.get()) {
                    fileRequests.remove(requestCode, request);
                    state.requestCode = -1;
                    return;
                }
                Intent intent;
                if (mode == 1) {
                    intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
                    intent.addCategory(Intent.CATEGORY_OPENABLE);
                    intent.setType("*/*");
                    if (initial != null && !initial.isEmpty())
                        intent.putExtra(Intent.EXTRA_TITLE, initial);
                } else if (mode == 2) {
                    intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
                } else {
                    intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                    intent.addCategory(Intent.CATEGORY_OPENABLE);
                    intent.setType("*/*");
                }
                act.startActivityForResult(intent, requestCode);
            } catch (RuntimeException failure) {
                Log.e(TAG, "showFileDialog failed", failure);
                if (requestCode >= 0)
                    fileRequests.remove(requestCode, request);
                state.requestCode = -1;
                finish(request, state, -1, "");
            }
        });
    }

    private static int allocateFileRequestCode(long request) {
        final int span = FILE_REQUEST_MAX - FILE_REQUEST_BASE + 1;
        final int candidate = FILE_REQUEST_BASE + (int) ((request & FILE_REQUEST_MASK) % span);
        for (int i = 0; i < span; ++i) {
            int code = candidate + i;
            if (code > FILE_REQUEST_MAX)
                code -= span;
            if (!fileRequests.containsKey(code))
                return code;
        }
        return candidate;
    }

    /**
     * Called from KRKRActivity.onActivityResult. Returns true when the request
     * code belongs to HostUiBridge (even if the request was already cancelled).
     */
    public static boolean onActivityResult(Activity act, int requestCode, int resultCode,
                                           Intent data) {
        final Long request = fileRequests.remove(requestCode);
        if (request == null)
            return false;
        final RequestState state = requests.get(request);
        if (state == null)
            return true;
        String uri = "";
        int code = -1;
        if (resultCode == Activity.RESULT_OK && data != null) {
            final Uri dataUri = data.getData();
            if (dataUri != null) {
                uri = dataUri.toString();
                if (!uri.isEmpty())
                    code = 0;
            }
        }
        finish(request, state, code, uri);
        return true;
    }

    /** Completes all pending requests with cancel (-1) exactly once and dismisses dialogs. */
    public static void cancelAll(Activity act) {
        final ArrayList<Long> ids = new ArrayList<>(requests.keySet());
        fileRequests.clear();
        for (long request : ids) {
            final RequestState state = requests.get(request);
            if (state != null)
                finish(request, state, -1, "");
        }
    }

    /** Completes one pending request with cancel (-1) if it is still pending. */
    public static void cancelRequest(Activity act, long request) {
        final RequestState state = requests.get(request);
        if (state != null)
            finish(request, state, -1, "");
    }
}
