using System;
using System.IO;

namespace SyPlay {
    // Both launchers use the same fixed choices. A settings file never supplies command text.
    internal sealed class ShutterOptions {
        public bool At48, ShortLight, Boost=true;
        public string Arguments(bool leap) {
            return (leap ? (At48 ? " --seq-hz 48" : " --seq-hz 60") : "")+
                (ShortLight ? " --seq-lit 1.6" : " --seq-lit 2")+(Boost ? "" : " --no-seq-boost");
        }
        public static ShutterOptions Load(string folder) {
            var result=new ShutterOptions();
            try {
                string path=Path.Combine(folder,"shutter.ini");
                if(File.Exists(path)) foreach(string line in File.ReadAllLines(path)) {
                    if(line=="beat=48") result.At48=true;
                    if(line=="lit=1.6") result.ShortLight=true;
                    if(line=="boost=0") result.Boost=false;
                }
            } catch(IOException) {} catch(UnauthorizedAccessException) {}
            return result;
        }
        public string CardArguments(int owner) {
            return "--signal sequential --clock-leap --seq-card --owner "+owner+Arguments(true)+" --stats --full-quality";
        }
        public bool Save(string folder) {
            try {
                Directory.CreateDirectory(folder);
                File.WriteAllText(Path.Combine(folder,"shutter.ini"),
                    "beat="+(At48?"48":"60")+"\nlit="+(ShortLight?"1.6":"2")+"\nboost="+(Boost?"1":"0")+"\n");
                return true;
            } catch(IOException) { return false; } catch(UnauthorizedAccessException) { return false; }
        }
    }
}
