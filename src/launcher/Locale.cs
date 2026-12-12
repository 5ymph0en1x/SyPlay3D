using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Web.Script.Serialization;

namespace SyPlay {
    // English strings are the keys, so a missing translation stays readable.
    internal static class Locale {
        static readonly Dictionary<string,string> French = LoadFrench();

        static Dictionary<string,string> LoadFrench() {
            using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("fr.json"))
            using (var reader = new StreamReader(stream)) {
                return new JavaScriptSerializer().Deserialize<Dictionary<string,string>>(reader.ReadToEnd());
            }
        }

        public static string Text(string english, bool french) {
            string translation;
            return french && French.TryGetValue(english, out translation) ? translation : english;
        }
    }
}
