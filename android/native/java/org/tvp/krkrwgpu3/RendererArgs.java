package org.tvp.krkrwgpu3;

import java.util.ArrayList;
import java.util.List;

/**
 * Host-side mirror of TVPInitProgramArguments/TVPGetCommandLine renderer selection.
 *
 * <p>{@code gameargs} corresponds to native argv[1..], so its first item is the game entry.
 * Parsing follows cpp/core/utils/TVPSettings.cpp: options are normalized (a leading "--" of
 * more than two characters drops one '-'), a bare option folds the next non-option argument
 * as its value or becomes "yes", a literal "--" stops option parsing, and the first "-render"
 * option wins. Null list elements are ignored because native argv cannot contain them.
 */
public final class RendererArgs {
    /** Requested value of the first "-render" option (null if absent) and effective renderer. */
    public static final class Selection {
        public final String requested;
        public final String effective;

        Selection(String requested, String effective) {
            this.requested = requested;
            this.effective = effective;
        }
    }

    private static final class Option {
        final String name;
        final String value;

        Option(String name, String value) {
            this.name = name;
            this.value = value;
        }
    }

    private RendererArgs() {}

    public static Selection select(List<String> gameargs, String defaultRenderer) {
        String requested = null;
        for (Option option : parse(gameargs)) {
            if ("-render".equals(option.name)) {
                requested = option.value;
                break;
            }
        }
        String effective = defaultRenderer;
        if (requested != null) {
            if ("software".equals(requested) || "sw".equals(requested))
                effective = "software";
            else if ("wgpu".equals(requested) && "wgpu".equals(defaultRenderer))
                effective = "wgpu";
        }
        return new Selection(requested, effective);
    }

    private static List<Option> parse(List<String> gameargs) {
        List<Option> options = new ArrayList<>();
        if (gameargs == null)
            return options;
        boolean argumentStopped = false;
        String pendingOption = null;
        int fileArgumentCount = 0;
        for (String arg : gameargs) {
            if (arg == null)
                continue;
            if (argumentStopped) {
                options.add(new Option("-arg" + fileArgumentCount, arg));
                fileArgumentCount++;
                continue;
            }
            if (pendingOption != null) {
                if (!isOptionName(arg)) {
                    options.add(new Option(pendingOption, arg));
                    pendingOption = null;
                    continue;
                }
                options.add(new Option(pendingOption, "yes"));
                pendingOption = null;
            }
            if (!isOptionName(arg))
                continue;
            if ("--".equals(arg)) {
                argumentStopped = true;
                continue;
            }
            String option = normalizeOptionName(arg);
            int equals = option.indexOf('=');
            if (equals < 0) {
                pendingOption = option;
                continue;
            }
            options.add(new Option(option.substring(0, equals), option.substring(equals + 1)));
        }
        if (pendingOption != null)
            options.add(new Option(pendingOption, "yes"));
        return options;
    }

    private static boolean isOptionName(String arg) {
        return !arg.isEmpty() && arg.charAt(0) == '-';
    }

    private static String normalizeOptionName(String name) {
        if (name.length() > 2 && name.startsWith("--"))
            return name.substring(1);
        return name;
    }
}
