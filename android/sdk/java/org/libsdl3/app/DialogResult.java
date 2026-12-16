package org.libsdl3.app;

import java.util.concurrent.CountDownLatch;

/** One result per dialog. Completion may precede the worker's wait. */
public final class DialogResult<T> {
    private final CountDownLatch done = new CountDownLatch(1);
    private T result;

    public synchronized boolean complete(T value) {
        if (done.getCount() == 0) return false;
        result = value;
        done.countDown();
        return true;
    }

    public boolean isDone() {
        return done.getCount() == 0;
    }

    public T await(T cancelled) {
        try {
            done.await();
        } catch (InterruptedException e) {
            complete(cancelled);
            Thread.currentThread().interrupt();
        }
        return result;
    }
}
