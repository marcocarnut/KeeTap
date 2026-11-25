"""The little the agent needs of an event loop: sockets to read and timers,
on one thread, so nothing needs a lock. Python's selectors and a heap."""
import heapq
import itertools
import selectors
import time


class Timer:
    def __init__(self, when, cb):
        self.when, self.cb, self.cancelled = when, cb, False

    def cancel(self):
        self.cancelled = True


class Loop:
    def __init__(self):
        self.sel = selectors.DefaultSelector()
        self.timers = []
        self.seq = itertools.count()
        self.running = False

    def add_reader(self, fileobj, cb):
        self.sel.register(fileobj, selectors.EVENT_READ, cb)

    def remove_reader(self, fileobj):
        try:
            self.sel.unregister(fileobj)
        except (KeyError, ValueError):
            pass

    def call_later(self, secs, cb):
        t = Timer(time.monotonic() + secs, cb)
        heapq.heappush(self.timers, (t.when, next(self.seq), t))
        return t

    def call_soon(self, cb):
        return self.call_later(0, cb)

    def stop(self):
        self.running = False

    def run_once(self, max_wait=1.0):
        now = time.monotonic()
        wait = max_wait
        while self.timers and self.timers[0][2].cancelled:
            heapq.heappop(self.timers)
        if self.timers:
            wait = max(0.0, min(wait, self.timers[0][0] - now))
        for key, _ in self.sel.select(wait) if self.sel.get_map() else self._sleep(wait):
            key.data(key.fileobj)
        now = time.monotonic()
        while self.timers and self.timers[0][0] <= now:
            _, _, t = heapq.heappop(self.timers)
            if not t.cancelled:
                t.cb()

    @staticmethod
    def _sleep(wait):
        time.sleep(wait)
        return []

    def run(self):
        self.running = True
        while self.running:
            self.run_once()
