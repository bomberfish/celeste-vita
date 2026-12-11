// FastIgnoreCase must agree with Mono's StringComparer.OrdinalIgnoreCase on
// equality, and its hash must be equal for every pair it calls equal.
using System; using CelesteVita;
class Check { static void Main() {
  var rng = new Random(7); var reference = StringComparer.OrdinalIgnoreCase; var fast = FastIgnoreCase.Instance;
  string alphabet = "aAzZmM_/09 ıIİiéÉßẞσΣςяЯǅǆǄﬀ\u00b5\u039c\u1e9e\u0130\u0131";
  long cases = 0, bad = 0;
  for (int n = 0; n < 2000000; n++) {
    int len = rng.Next(0, 6); var a = new char[len]; var b = new char[len];
    for (int i = 0; i < len; i++) {
      a[i] = rng.Next(4) == 0 ? (char) rng.Next(0x20, 0xffff) : alphabet[rng.Next(alphabet.Length)];
      char c = a[i]; int r = rng.Next(4);
      b[i] = r == 0 ? char.ToUpperInvariant(c) : r == 1 ? char.ToLowerInvariant(c) : r == 2 ? alphabet[rng.Next(alphabet.Length)] : c;
    }
    string x = new string(a), y = new string(b); cases++;
    bool want = reference.Equals(x, y), got = fast.Equals(x, y);
    if (want != got || (got && fast.GetHashCode(x) != fast.GetHashCode(y))) { if (bad++ < 10) Console.WriteLine("MISMATCH '" + x + "' '" + y + "' ref=" + want + " fast=" + got); }
  }
  Console.WriteLine(cases + " pairs, " + bad + " mismatches"); Environment.Exit(bad == 0 ? 0 : 1);
}}
