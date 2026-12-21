import org.tvp.krkrwgpu3.RendererArgs;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Objects;

/** Host JVM tests for the pure Java renderer argument parser. */
public class RendererArgsTest {
    private static int checks;

    private static List<String> gameargs(String... options) {
        List<String> args = new ArrayList<>();
        args.add("@fixture");
        args.addAll(Arrays.asList(options));
        args.add("-savedir=@savedata");
        return args;
    }

    private static void check(String label, List<String> gameargs, String defaultRenderer,
                              String requested, String effective) {
        RendererArgs.Selection selection = RendererArgs.select(gameargs, defaultRenderer);
        if (!Objects.equals(requested, selection.requested)
                || !Objects.equals(effective, selection.effective)) {
            throw new AssertionError(label + ": requested=" + selection.requested
                    + " effective=" + selection.effective + ", expected requested=" + requested
                    + " effective=" + effective);
        }
        checks++;
    }

    private static void check(String label, List<String> gameargs, String requested,
                              String effective) {
        check(label, gameargs, "wgpu", requested, effective);
    }

    public static void main(String[] args) {
        // No option, explicit wgpu/software and the sw alias.
        check("no render option", gameargs(), null, "wgpu");
        check("empty argument list", new ArrayList<>(), null, "wgpu");
        check("wgpu", gameargs("-render=wgpu"), "wgpu", "wgpu");
        check("software", gameargs("-render=software"), "software", "software");
        check("sw", gameargs("-render=sw"), "sw", "software");

        // Empty, case mismatched, legacy aliases and unknown values keep the default.
        check("empty value", gameargs("-render="), "", "wgpu");
        check("upper case wgpu", gameargs("-render=WGPU"), "WGPU", "wgpu");
        check("upper case software", gameargs("-render=SOFTWARE"), "SOFTWARE", "wgpu");
        check("legacy opengl", gameargs("-render=opengl"), "opengl", "wgpu");
        check("legacy gl", gameargs("-render=gl"), "gl", "wgpu");
        check("legacy gpu", gameargs("-render=gpu"), "gpu", "wgpu");
        check("legacy vulkan", gameargs("-render=vulkan"), "vulkan", "wgpu");
        check("unknown", gameargs("-render=unknown"), "unknown", "wgpu");

        // First matching -render wins regardless of later duplicates.
        check("dup wgpu opengl", gameargs("-render=wgpu", "-render=opengl"), "wgpu", "wgpu");
        check("dup opengl wgpu", gameargs("-render=opengl", "-render=wgpu"), "opengl", "wgpu");
        check("dup software wgpu", gameargs("-render=software", "-render=wgpu"), "software",
                "software");
        check("dup wgpu software", gameargs("-render=wgpu", "-render=software"), "wgpu", "wgpu");
        check("dup separated", gameargs("-render", "wgpu", "-render", "software"), "wgpu", "wgpu");

        // Separated option/value forms and bare pending options.
        check("sep wgpu", gameargs("-render", "wgpu"), "wgpu", "wgpu");
        check("sep software", gameargs("-render", "software"), "software", "software");
        check("sep trailing bare", gameargs("-render"), "yes", "wgpu");
        check("sep bare before option",
                Arrays.asList("@fixture", "-render", "-savedir=/x"), "yes", "wgpu");
        check("sep bare before render option",
                gameargs("-render", "-render=wgpu"), "yes", "wgpu");
        check("sep bare before stop",
                Arrays.asList("@fixture", "-render", "--", "-render=software"), "yes", "wgpu");
        check("sep software then trailing bare",
                gameargs("-render=software", "-render"), "software", "software");
        check("sep empty value", Arrays.asList("@fixture", "-render", ""), "", "wgpu");
        check("sep value with equals", Arrays.asList("@fixture", "-render", "wgpu=1"), "wgpu=1",
                "wgpu");
        check("sep option-like value",
                Arrays.asList("@fixture", "-render", "-wgpu"), "yes", "wgpu");

        // Double-dash option name normalization happens once before splitting at the first '='.
        check("double wgpu", gameargs("--render=wgpu"), "wgpu", "wgpu");
        check("double software", gameargs("--render=software"), "software", "software");
        check("double empty", gameargs("--render="), "", "wgpu");
        check("double sep software", gameargs("--render", "software"), "software", "software");
        check("double sep wgpu", gameargs("--render", "wgpu"), "wgpu", "wgpu");
        check("double trailing bare", gameargs("--render"), "yes", "wgpu");
        check("triple dash normalized once", gameargs("---render=software"), null, "wgpu");
        check("unmatched option name", gameargs("-renderx=software"), null, "wgpu");

        // Values containing '=' split only at the first one.
        check("value with equals", gameargs("-render=wgpu=1"), "wgpu=1", "wgpu");

        // "--" stops option parsing; earlier options still apply.
        check("stop before software", gameargs("--", "-render=software"), null, "wgpu");
        check("stop before wgpu", gameargs("--", "-render=wgpu"), null, "wgpu");
        check("stop after software",
                gameargs("-render=software", "--", "-render=wgpu"), "software", "software");
        check("stop with bare before", Arrays.asList("@fixture", "--", "-render=software"), null,
                "wgpu");
        check("stop as first element", Arrays.asList("--", "-render=software"), null, "wgpu");

        // Other options do not disturb -render handling.
        check("savedir before render",
                Arrays.asList("@fixture", "-savedir=/x", "-render=software"), "software",
                "software");
        check("pending savedir before render",
                Arrays.asList("@fixture", "-savedir", "-render=software"), "software", "software");
        check("empty value element without pending",
                Arrays.asList("@fixture", "", "-render=software"), "software", "software");

        // Null list elements are skipped without consuming pending options.
        check("null option in list",
                new ArrayList<>(Arrays.asList("@fixture", null, "-render=software", null)),
                "software", "software");
        check("null pending bridge",
                new ArrayList<>(Arrays.asList("@fixture", "-render", null, "software")),
                "software", "software");
        check("only null elements", new ArrayList<>(Arrays.asList((String) null)), null, "wgpu");
        check("null argument list", null, null, "wgpu");

        // Non-wgpu default builds only accept software/sw and ignore wgpu.
        check("software default no option", gameargs(), "software", null, "software");
        check("software default wgpu", gameargs("-render=wgpu"), "software", "wgpu", "software");
        check("software default software", gameargs("-render=software"), "software", "software",
                "software");
        check("software default sw", gameargs("-render=sw"), "software", "sw", "software");

        // Native scans argv[1..] even when the game entry itself looks like an option.
        check("entry parsed as option", Arrays.asList("-render=software"), "software",
                "software");

        if (checks != 54)
            throw new AssertionError("unexpected check count " + checks);
        System.out.println("RendererArgsTest passed");
    }
}
