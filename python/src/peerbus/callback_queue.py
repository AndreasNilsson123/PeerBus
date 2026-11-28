"""Internal: the thread that runs application handlers."""

import threading
from collections import deque
from collections.abc import Callable

Job = Callable[[], None]


class CallbackQueue:
    """Runs jobs one at a time, in the order posted, on its own thread.

    A job must not raise.
    """

    def __init__(self, capacity: int) -> None:
        """At most ``capacity`` jobs wait, not counting the one running."""
        self._capacity = capacity
        self._jobs: deque[Job] = deque()
        self._changed = threading.Condition()
        self._stopped = False
        self._thread = threading.Thread(
            target=self._run, name="peerbus-callbacks", daemon=True
        )
        self._thread.start()

    def try_post(self, job: Job) -> bool:
        """Returns False if the queue is full or stopped."""
        with self._changed:
            if self._stopped or len(self._jobs) >= self._capacity:
                return False
            self._jobs.append(job)
            self._changed.notify()
        return True

    def stop(self) -> None:
        """Finishes the running job, discards the rest and ends the thread.

        Must not be called from a job.
        """
        with self._changed:
            self._stopped = True
            self._changed.notify_all()
        self._thread.join()
        with self._changed:
            self._jobs.clear()

    def on_callback_thread(self) -> bool:
        return threading.current_thread() is self._thread

    def _run(self) -> None:
        while True:
            with self._changed:
                self._changed.wait_for(lambda: self._stopped or self._jobs)
                if self._stopped:
                    return
                job = self._jobs.popleft()
            job()
