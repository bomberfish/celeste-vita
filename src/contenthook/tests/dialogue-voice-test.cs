using System;
using System.Collections;
using System.Reflection;
using CelesteVita;

class DialogueVoiceTest
{
    sealed class Opening : IEnumerator, IDisposable
    {
        public int Steps, Disposals;
        public object Current { get { return "opening"; } }
        public bool MoveNext() { return ++Steps <= 2; }
        public void Reset() { throw new NotSupportedException(); }
        public void Dispose() { Disposals++; }
    }

    static void Check(bool condition, string message)
    {
        if (!condition)
            throw new Exception(message);
    }

    static void Main(string[] args)
    {
        int now = 100, polls = 0, reports = 0;
        bool loading = true, timeout = false;
        var opening = new Opening();
        var gate = new DialogueVoiceWait.Gate(opening, () => { polls++; return loading; },
            () => now, 5000, (elapsed, expired) => { reports++; timeout = expired; });
        Check(gate.MoveNext() && (string) gate.Current == "opening", "Opening changed");
        Check(gate.MoveNext() && polls == 0, "Wait interrupted the opening animation");
        Check(gate.MoveNext() && gate.Current == null, "Cold audio did not yield");
        now += 1000;
        Check(gate.MoveNext() && opening.Steps == 3, "Opening restarted while waiting");
        loading = false;
        Check(!gate.MoveNext() && reports == 1 && !timeout, "Ready audio did not release text");
        Check(!gate.MoveNext() && reports == 1, "Completed wait restarted");
        gate.Dispose();
        gate.Dispose();
        Check(opening.Disposals == 1, "Opening cleanup ran more than once");

        opening = new Opening();
        gate = new DialogueVoiceWait.Gate(opening, () => false, () => now, 5000);
        Check(gate.MoveNext() && gate.MoveNext() && !gate.MoveNext(), "Warm voice added a frame");

        now = int.MaxValue - 10;
        gate = new DialogueVoiceWait.Gate(new Opening(), () => true, () => now, 5000,
            (elapsed, expired) => { timeout = expired; Check(elapsed == 5000, "Clock wrap broke timeout"); });
        gate.MoveNext();
        gate.MoveNext();
        Check(gate.MoveNext(), "Cold voice did not wait");
        now = unchecked(now + 5000);
        Check(!gate.MoveNext() && timeout, "Failed audio trapped the dialogue");

        loading = true;
        gate = new DialogueVoiceWait.Gate(new Opening(), () => loading, () => now, 5000);
        gate.MoveNext();
        gate.MoveNext();
        gate.MoveNext();
        loading = false; // Explicit page skipping bypasses an outstanding load.
        Check(!gate.MoveNext(), "Skip did not release the wait");

        opening = new Opening();
        gate = new DialogueVoiceWait.Gate(opening, () => true, () => now, 5000);
        gate.MoveNext();
        gate.Dispose();
        Check(!gate.MoveNext() && opening.Disposals == 1, "Cancellation kept the iterator alive");

        Assembly.LoadFrom(args[0]);
        Assembly.LoadFrom(args[1]);
        Check(DialogueVoiceWait.Build().Length == 2, "Supplied textbox shape not supported");
        DialogueVoiceWait.VerifyReference();
        Console.WriteLine("PASS: opening order, warm/cold audio, timeout/clock wrap, skipping, disposal, supplied-method wrapper");
    }
}
