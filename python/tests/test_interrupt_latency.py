"""Tests for interrupt latency in long-running searches.

These tests measure how quickly interrupt() stops a search, ensuring that the
resumable search with stop predicates provides responsive interrupts.
"""
import os
import platform
import random
import signal
import subprocess
import sys
import threading
import time
import unittest

import logical
from logical import sat, csp, logic

# A search polls its stop flag every 256 units of work, so it returns well under a millisecond after interrupt() on
# a native machine; the bound leaves room for thread scheduling on shared CI runners and emulated wheels (x86_64
# under Rosetta), while still failing if an interrupt ever waited for a whole budget slice again (seconds).
LATENCY_LIMIT_MS = 250


def _translated() -> bool:
    """Whether this process runs under binary translation (an x86_64 wheel tested under Rosetta on Apple silicon),
    where wall-clock latencies swing by tens of times from one run to the next and say nothing about the code."""
    if sys.platform != "darwin" or platform.machine() != "x86_64":
        return False
    done = subprocess.run(["sysctl", "-n", "sysctl.proc_translated"], capture_output=True, text=True, check=False)
    return done.stdout.strip() == "1"


@unittest.skipIf(_translated(), "latency is not measurable under Rosetta translation")
class TestInterruptLatency(unittest.TestCase):
    """Test that interrupt() returns within a bounded latency for hard instances."""

    def test_sat_interrupt_latency_pigeonhole(self):
        """Test SAT solver interrupt latency on pigeonhole(13,12)."""
        s = sat.Solver(bootstrap_with=sat.pigeonhole(13, 12)[1])
        
        # Measure interrupt latency
        interrupt_time = None
        return_time = None
        
        def solve_in_thread():
            nonlocal return_time
            s.solve()
            return_time = time.perf_counter()
        
        def interrupt_after_delay():
            nonlocal interrupt_time
            time.sleep(0.2)
            interrupt_time = time.perf_counter()
            s.interrupt()
        
        t1 = threading.Thread(target=solve_in_thread)
        t2 = threading.Thread(target=interrupt_after_delay)
        t1.start()
        t2.start()
        t1.join()
        t2.join()
        
        # Measure latency: time from interrupt call to solve return
        if interrupt_time and return_time:
            latency_ms = (return_time - interrupt_time) * 1000
            print(f"SAT interrupt latency (pigeonhole 13,12): {latency_ms:.2f} ms")
            self.assertLess(latency_ms, LATENCY_LIMIT_MS, f"Interrupt latency {latency_ms:.2f} ms exceeds {LATENCY_LIMIT_MS} ms")

    def test_csp_interrupt_latency_queens(self):
        """Test CSP solver interrupt latency on large queens (N=11)."""
        m = csp.Model()
        n = 11
        q = m.int_vars(n, 0, n - 1, "q")
        m.all_different(q)
        m.all_different(q, offsets=list(range(n)))
        m.all_different(q, offsets=[-i for i in range(n)])
        
        # Measure interrupt latency for all-solutions enumeration
        interrupt_time = None
        return_time = None
        
        def solve_in_thread():
            nonlocal return_time
            solutions = csp.solve_all(m)
            # Consume the iterator to run the search
            list(solutions)
            return_time = time.perf_counter()
        
        def interrupt_after_delay():
            nonlocal interrupt_time
            time.sleep(0.2)
            interrupt_time = time.perf_counter()
            m.interrupt()
        
        t1 = threading.Thread(target=solve_in_thread)
        t2 = threading.Thread(target=interrupt_after_delay)
        t1.start()
        t2.start()
        t1.join()
        t2.join()
        
        # Measure latency
        if interrupt_time and return_time:
            latency_ms = (return_time - interrupt_time) * 1000
            print(f"CSP interrupt latency (queens N=11): {latency_ms:.2f} ms")
            self.assertLess(latency_ms, LATENCY_LIMIT_MS, f"Interrupt latency {latency_ms:.2f} ms exceeds {LATENCY_LIMIT_MS} ms")

    @unittest.skipIf(sys.platform == "win32", "os.kill ends the process on Windows")
    def test_csp_ctrl_c_latency(self):
        """Ctrl-C stops a CSP search whose decisions are costly, with and without a node budget."""
        rng = random.Random(3)
        m = csp.Model()
        xs = m.int_vars(40, 0, 1)
        m.add(sum(2 * x for x in xs) == m.int_var([39, 41]))  # an even sum, an odd value: hours of search
        for _ in range(1500):
            m.add(sum(rng.choice([1, 2, 3]) * x for x in rng.sample(xs, 12)) <= 20)

        # Better solutions a few decisions apart, each of which once started a new slice. The budget ends the search
        # in seconds, so that a regression fails rather than hangs.
        better = csp.Model()
        digits = better.int_vars(5, 0, 59)
        better.add(digits[3] + digits[4] <= 100)
        better.maximize(sum(d * 60**(4 - i) for i, d in enumerate(digits)))

        for name, search in (("solve", lambda: csp.solve(m)),
                             ("solve, max_nodes", lambda: csp.solve(m, max_nodes=600_000)),
                             ("solve_all", lambda: next(csp.solve_all(m), None)),
                             ("solve, better solutions", lambda: csp.solve(better, max_nodes=400_000))):
            with self.subTest(name):
                sent = []

                def press():
                    time.sleep(0.2)
                    sent.append(time.perf_counter())
                    os.kill(os.getpid(), signal.SIGINT)

                presser = threading.Thread(target=press)
                with self.assertRaises(KeyboardInterrupt):
                    presser.start()
                    search()
                latency_ms = (time.perf_counter() - sent[0]) * 1000
                presser.join()
                self.assertLess(latency_ms, LATENCY_LIMIT_MS)

    def test_csp_interrupt_of_a_small_model_with_an_objective(self):
        """Model.interrupt() from another thread stops the search of four variables and an objective, once searched with
        the GIL held, which the thread needs; timed from the start for that reason."""
        m = csp.Model()
        four = m.int_vars(4, 0, 60)
        m.maximize(sum(d * 61**(3 - i) for i, d in enumerate(four)))
        timer = threading.Timer(0.2, m.interrupt)
        start = time.perf_counter()
        timer.start()
        r = csp.solve(m, max_nodes=400_000)  # a bound, so that a regression fails rather than hangs
        elapsed = time.perf_counter() - start
        timer.join()
        self.assertEqual(r.status, "satisfiable")
        self.assertLess(elapsed, 0.2 + LATENCY_LIMIT_MS / 1000)

    def test_logic_interrupt_latency_naive_reverse(self):
        """Test logic engine interrupt latency on naive reverse query."""
        p = logic.Program("""
app([], L, L).
app([H|T], L, [H|R]) :- app(T, L, R).

nrev([], []).
nrev([H|T], R) :- nrev(T, RT), app(RT, [H], R).

count(0) :- !.
count(N) :- M is N - 1, count(M).
""")
        
        # Measure interrupt latency for a long-running query
        interrupt_time = None
        return_time = None
        query_obj = None
        
        def query_in_thread():
            nonlocal return_time, query_obj
            query_obj = p.query("count(10000000)", max_inferences=None)
            list(query_obj)  # Consume the query iterator
            return_time = time.perf_counter()
        
        def interrupt_after_delay():
            nonlocal interrupt_time
            time.sleep(0.2)
            interrupt_time = time.perf_counter()
            p.interrupt()
        
        t1 = threading.Thread(target=query_in_thread)
        t2 = threading.Thread(target=interrupt_after_delay)
        t1.start()
        t2.start()
        t1.join()
        t2.join()
        
        # Measure latency
        if interrupt_time and return_time:
            latency_ms = (return_time - interrupt_time) * 1000
            print(f"Logic interrupt latency (count/10M): {latency_ms:.2f} ms")
            self.assertLess(latency_ms, LATENCY_LIMIT_MS, f"Interrupt latency {latency_ms:.2f} ms exceeds {LATENCY_LIMIT_MS} ms")


if __name__ == '__main__':
    unittest.main()
