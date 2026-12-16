import org.libsdl3.app.DialogResult;

public class DialogResultTest {
    public static void main(String[] args) throws InterruptedException {
        DialogResult<String> input = new DialogResult<>();
        if (!input.complete("") || input.complete("late") || !"".equals(input.await(null))) {
            throw new AssertionError("empty input or early completion lost");
        }
        DialogResult<Integer> message = new DialogResult<>();
        Thread worker = new Thread(() -> {
            if (message.await(-1) != -1) throw new AssertionError("late selection");
        });
        worker.setUncaughtExceptionHandler((thread, error) -> System.exit(1));
        worker.start();
        message.complete(-1);
        if (message.complete(1)) throw new AssertionError("duplicate completion");
        worker.join(1000);
        if (worker.isAlive()) throw new AssertionError("worker still blocked");

        DialogResult<Integer> next = new DialogResult<>();
        Thread.currentThread().interrupt();
        if (next.await(-1) != -1 || !Thread.interrupted() || next.complete(1)) {
            throw new AssertionError("interruption lost");
        }
    }
}
