// Host check for TrackerTypes: rebuild Monocle.Tracker's constructor from the
// real Celeste.exe and run both against initialized tracked-type tables.
using System; using System.Collections; using System.Reflection; using System.Runtime.Serialization; using CelesteVita;
class Check { static void Main(string[] a) {
  var celeste = Assembly.LoadFrom(a[0]);
  Type tracker = celeste.GetType("Monocle.Tracker", true);
  tracker.GetMethod("Initialize", BindingFlags.Public | BindingFlags.Static).Invoke(null, null);
  var ctor = tracker.GetConstructor(Type.EmptyTypes);
  var dm = TrackerTypes.Generate(ctor);
  object reference = ctor.Invoke(null);
  object rebuilt = FormatterServices.GetUninitializedObject(tracker);
  dm.Invoke(null, new[] { rebuilt });
  foreach (string name in new[] { "Entities", "Components" }) {
    var r = (IDictionary) tracker.GetProperty(name).GetValue(reference, null);
    var b = (IDictionary) tracker.GetProperty(name).GetValue(rebuilt, null);
    var cmp = b.GetType().GetProperty("Comparer").GetValue(b, null);
    if (!(cmp is TypeRefComparer)) throw new Exception(name + " comparer " + cmp);
    if (r.Count != b.Count) throw new Exception(name + " count " + r.Count + " vs " + b.Count);
    foreach (DictionaryEntry e in r) if (!b.Contains(e.Key)) throw new Exception(name + " missing " + e.Key);
    Console.WriteLine(name + ": " + b.Count + " types, same keys, reference comparer");
  }
  TrackerTypes.Build();
  TrackerTypes.VerifyPatched();
}}
