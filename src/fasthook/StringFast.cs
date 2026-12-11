// String.StartsWith(string) and EndsWith(string), the culture-sensitive
// overloads Celeste calls every step on animation names (PlayerSprite.Running
// is LastAnimationID.StartsWith("run")). On Mono each call runs the full
// Unicode collator. For strings made only of ASCII letters, digits and '_',
// under the invariant or an English culture, the culture-aware prefix/suffix
// test equals the ordinal one (verified against Mono's own collator over
// 900,000 random cases in invariant, en-US and en-GB); those take the ordinal
// path. Everything else calls the comparison overload the original calls.
using System;
using System.Globalization;

namespace CelesteVita.Fast
{
    public static class StringFast
    {
        static CultureInfo verified;

        static bool OrdinalSafeCulture()
        {
            CultureInfo culture = CultureInfo.CurrentCulture;
            if ((object) culture == (object) verified)
                return true;
            string name = culture.Name;
            if (name.Length == 0 || name == "en" || (name.Length > 3 && name[0] == 'e' && name[1] == 'n' && name[2] == '-'))
            {
                verified = culture;
                return true;
            }
            return false;
        }

        static bool Simple(string s)
        {
            for (int i = 0; i < s.Length; i++)
            {
                char c = s[i];
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
                    return false;
            }
            return true;
        }

        public static bool StartsWith(string self, string value)
        {
            if ((object) value == null)
                throw new ArgumentNullException("value");
            if (Simple(value) && Simple(self) && OrdinalSafeCulture())
            {
                if (self.Length < value.Length)
                    return false;
                for (int i = 0; i < value.Length; i++)
                    if (self[i] != value[i])
                        return false;
                return true;
            }
            return self.StartsWith(value, StringComparison.CurrentCulture);
        }

        public static bool EndsWith(string self, string value)
        {
            if ((object) value != null && Simple(value) && Simple(self) && OrdinalSafeCulture())
            {
                int start = self.Length - value.Length;
                if (start < 0)
                    return false;
                for (int i = 0; i < value.Length; i++)
                    if (self[start + i] != value[i])
                        return false;
                return true;
            }
            return self.EndsWith(value, StringComparison.CurrentCulture);
        }
    }
}
