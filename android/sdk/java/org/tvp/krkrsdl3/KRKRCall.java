package org.tvp.krkrsdl3;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.view.MenuItem;
import android.view.ViewGroup;
import android.view.Menu;
import android.view.inputmethod.InputMethodManager;
import android.widget.PopupMenu;
import android.widget.EditText;
import android.view.View;

import org.libsdl3.app.SDLActivity;
import org.libsdl3.app.DialogResult;

public class KRKRCall {
    /**
     * 输入对话框
     */
    private static final ThreadLocal<DialogResult<String>> pendingInput = new ThreadLocal<>();
    private static final ThreadLocal<String> lastInput = new ThreadLocal<>();
    private static AlertDialog inputDialog;
    private static DialogResult<String> activeInput;
    private static PopupMenu activeMenu;

    static void cancelDialogs(Activity owner) {
        if (owner != SDLActivity.getContext()) return;
        if (activeInput != null) activeInput.complete(null);
        if (inputDialog != null) inputDialog.dismiss();
        if (activeMenu != null) activeMenu.dismiss();
        activeMenu = null;
        inputDialog = null;
        activeInput = null;
    }

    public static void ShowInputBox(String title, String prompt, String text, String[] buttons) {
        final Activity act = SDLActivity.getContext();
        final DialogResult<String> request = new DialogResult<>();
        pendingInput.set(request);
        if (act == null || buttons.length == 0) {
            request.complete(null);
            return;
        }
        act.runOnUiThread(() -> {
            if (act != SDLActivity.getContext() || act.isFinishing() || act.isDestroyed()
                    || request.isDone() || (activeInput != null && !activeInput.isDone())) {
                request.complete(null);
                return;
            }
            try {
                final EditText edit = new EditText(act);
                edit.setText(text);
                edit.selectAll();
                AlertDialog.Builder builder = new AlertDialog.Builder(act)
                        .setTitle(title).setMessage(prompt).setView(edit).setCancelable(false)
                        .setPositiveButton(buttons[0], (d, which) ->
                                request.complete(edit.getText().toString()));
                if (buttons.length >= 2) {
                    builder.setNegativeButton(buttons[1], (d, which) -> request.complete(null));
                }
                final AlertDialog dialog = builder.create();
                dialog.setOnDismissListener(d -> {
                    request.complete(null);
                    if (activeInput == request) {
                        inputDialog = null;
                        activeInput = null;
                    }
                });
                activeInput = request;
                inputDialog = dialog;
                dialog.show();
                edit.requestFocus();
                InputMethodManager imm = (InputMethodManager) act.getSystemService(Context.INPUT_METHOD_SERVICE);
                if (imm != null) imm.showSoftInput(edit, InputMethodManager.SHOW_IMPLICIT);
            } catch (RuntimeException failure) {
                request.complete(null);
                if (inputDialog != null) inputDialog.dismiss();
                inputDialog = null;
                activeInput = null;
            }
        });
    }

    public static int WaitInputResult() {
        DialogResult<String> request = pendingInput.get();
        pendingInput.remove();
        if (request != null && android.os.Looper.myLooper() == android.os.Looper.getMainLooper()) {
            request.complete(null);
        }
        String value = request == null ? null : request.await(null);
        lastInput.set(value == null ? "" : value);
        return value == null ? -1 : 0;
    }

    public static String GetInputResult() {
        String value = lastInput.get();
        lastInput.remove();
        return value == null ? "" : value;
    }

    /**
     * 菜单栏
     */
    public enum MenuItemType {
        NORMAL,
        CHECKBOX,
        SUBMENU,
        SEPARATOR
    }
    public static class MenuItemData {
        public int id;
        public String caption;
        public MenuItemType type;
        public boolean checked;
        public int order;
        public MenuItemData[] children;
        public MenuItemData(int id, String caption) {
            this.id = id;
            this.caption = caption;
            this.type = MenuItemType.NORMAL;
        }
        public MenuItemData asCheckbox(boolean checked) {
            this.type = MenuItemType.CHECKBOX;
            this.checked = checked;
            return this;
        }
        public MenuItemData asSeparator() {
            this.type = MenuItemType.SEPARATOR;
            return this;
        }
        public MenuItemData withChildren(MenuItemData... children) {
            this.type = MenuItemType.SUBMENU;
            this.children = children;
            return this;
        }
    }

    private static void buildMenu(Menu menu, MenuItemData[] items) {
        if (items == null) return;

        for (MenuItemData item : items) {
            if (item == null) continue;
            if (item.type == MenuItemType.SEPARATOR ||
                    (item.caption != null && item.caption.equals("-"))) {
                menu.add(0, item.id, item.order, "────────────────").setEnabled(false);
                continue;
            }
            if (item.children != null && item.children.length > 0) {
                android.view.SubMenu subMenu = menu.addSubMenu(0, item.id, item.order, item.caption);
                buildMenu(subMenu, item.children);
            } else {
                MenuItem menuItem = menu.add(0, item.id, item.order, item.caption);
                menuItem.setCheckable(item.type == MenuItemType.CHECKBOX);
                menuItem.setChecked(item.checked);
            }
        }
    }

    // 按钮事件回调
    static native void nativeOnMenuItemClick(int itemId, String itemCaption);
    static native void nativeOnMenuDismiss();
    private static native void nativeMenuResult(long request, int item);

    // Old kernels use the original callbacks.
    public static void showDynamicMenu(int x, int y, MenuItemData[] items) {
        showMenuRequest(0, x, y, items);
    }

    public static void showMenuRequest(long request, int x, int y, MenuItemData[] items) {
        final Activity act = SDLActivity.getContext();
        final java.util.concurrent.atomic.AtomicBoolean done =
                new java.util.concurrent.atomic.AtomicBoolean();
        Runnable cancel = () -> {
            if (!done.compareAndSet(false, true)) return;
            if (request == 0) nativeOnMenuDismiss();
            else nativeMenuResult(request, -1);
        };
        if (act == null) {
            cancel.run();
            return;
        }
        act.runOnUiThread(() -> {
            if (act != SDLActivity.getContext() || act.isFinishing() || act.isDestroyed()) {
                cancel.run();
                return;
            }
            ViewGroup root = act.findViewById(android.R.id.content);
            if (root == null) {
                cancel.run();
                return;
            }
            View anchor = new View(act);
            try {
                root.addView(anchor, 1, 1);
                anchor.setX(x);
                anchor.setY(y);
                PopupMenu popup = new PopupMenu(act, anchor);
                buildMenu(popup.getMenu(), items);
                popup.setOnMenuItemClickListener(item -> {
                    if (!done.compareAndSet(false, true)) return true;
                    if (request == 0) nativeOnMenuItemClick(item.getItemId(), item.getTitle().toString());
                    else nativeMenuResult(request, item.getItemId());
                    return true;
                });
                popup.setOnDismissListener(menu -> {
                    if (activeMenu == popup) activeMenu = null;
                    root.removeView(anchor);
                    cancel.run();
                });
                activeMenu = popup;
                popup.show();
            } catch (RuntimeException failure) {
                root.removeView(anchor);
                activeMenu = null;
                cancel.run();
            }
        });
    }
}
