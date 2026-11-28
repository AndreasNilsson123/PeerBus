import threading
import time

from peerbus.callback_queue import CallbackQueue

PATIENCE = 10


class BlockingJob:
    """Occupies the callback thread until ``release`` is set."""

    def __init__(self):
        self.started = threading.Event()
        self.release = threading.Event()

    def __call__(self):
        self.started.set()
        self.release.wait(PATIENCE)


def test_runs_jobs_in_order():
    queue = CallbackQueue(1000)
    order = []
    done = threading.Event()
    for number in range(100):
        assert queue.try_post(lambda number=number: order.append(number))
    assert queue.try_post(done.set)

    assert done.wait(PATIENCE)
    assert order == list(range(100))
    queue.stop()


def test_rejects_jobs_when_full():
    queue = CallbackQueue(1)
    blocker = BlockingJob()
    assert queue.try_post(blocker)
    assert blocker.started.wait(PATIENCE)

    assert queue.try_post(lambda: None)
    assert not queue.try_post(lambda: None)

    blocker.release.set()
    queue.stop()


def test_stop_discards_waiting_jobs():
    queue = CallbackQueue(1_000_000)
    blocker = BlockingJob()
    ran = []
    assert queue.try_post(blocker)
    assert blocker.started.wait(PATIENCE)

    stopper = threading.Thread(target=queue.stop)
    stopper.start()
    # Posting starts to fail once stop() has taken effect.
    while queue.try_post(lambda: ran.append(True)):
        time.sleep(0.001)
    blocker.release.set()
    stopper.join(PATIENCE)

    assert not stopper.is_alive()
    assert not ran
    assert not queue.try_post(lambda: None)


def test_knows_its_own_thread():
    queue = CallbackQueue(1)
    inside = []
    done = threading.Event()

    def job():
        inside.append(queue.on_callback_thread())
        done.set()

    assert queue.try_post(job)
    assert done.wait(PATIENCE)
    assert inside == [True]
    assert not queue.on_callback_thread()
    queue.stop()
