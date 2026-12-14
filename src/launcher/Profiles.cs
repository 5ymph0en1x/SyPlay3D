using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Reflection;

namespace SyPlay {
    internal static class ProfileCatalog {
        // The release author approves a specific profile for a specific Steam game.
        // Neither the user's compatibility confirmation nor learning can grant this status.
        static readonly Dictionary<string,string> approved=ReadApprovals();
        static Dictionary<string,string> ReadApprovals() {
            var entries=new Dictionary<string,string>(StringComparer.OrdinalIgnoreCase);
            using(var file=Assembly.GetExecutingAssembly().GetManifestResourceStream("official.txt"))
            using(var reader=new StreamReader(file)) {
                string line;
                while((line=reader.ReadLine())!=null) {
                    if(line.Length==0 || line.StartsWith("#")) continue;
                    var fields=line.Split('|');
                    if(fields.Length==3) entries.Add(fields[0]+"|"+fields[1],fields[2]);
                }
            }
            return entries;
        }

        static bool Check(string folder,string exe,Func<string,bool> valid) {
            if(String.IsNullOrEmpty(exe)) return false;
            try {
                var file=new FileInfo(Path.Combine(folder,Path.GetFileNameWithoutExtension(exe)+".ini"));
                return file.Exists && file.Length>0 && file.Length<=65536 &&
                    (file.Attributes&FileAttributes.ReparsePoint)==0 && valid(file.FullName);
            } catch(IOException) {} catch(UnauthorizedAccessException) {} catch(System.Security.SecurityException) {}
            return false;
        }
        static string Key(string id,string exe) { return id+"|"+Path.GetFileName(exe); }
        internal static bool Listed(string id,string exe) { return approved.ContainsKey(Key(id,exe)); }
        internal static bool IsOfficial(string id,string exe,string folder) {
            string hash;
            return approved.TryGetValue(Key(id,exe),out hash) &&
                Check(folder,exe,path=>Games.Same(Addon.Hash(path),hash));
        }

        internal static bool HasLocal(string exe,string folder) {
            return Check(folder,exe,IsCalibration);
        }
        // Recognize the v1 writer's output, including offline calibrations.
        // Only complete measurements applied by overlay_calibration count.
        static bool IsCalibration(string path) {
            using(var reader=File.OpenText(path)) {
                if(reader.ReadLine()!="# SyPlay AutoCalibrate v1") return false;
                var keys=new HashSet<string>();
                string line;
                while((line=reader.ReadLine())!=null) {
                    line=line.Split('#')[0].Trim();
                    if(line.Length==0) continue;
                    var parts=line.Split('=');
                    float value;
                    if(parts.Length!=2 || !float.TryParse(parts[1],NumberStyles.Float,
                        CultureInfo.InvariantCulture,out value) || float.IsNaN(value)) return false;
                    string key=parts[0].Trim();
                    if(!keys.Add(key)) return false;
                    float min=0, max=1;
                    switch(key) {
                        case "depth_flip_y": case "hud_linear":
                            if(value!=0 && value!=1) return false;
                            break;
                        case "sight_x": case "sight_y": case "objective_markers": case "convergence_follows": break;
                        case "convergence": min=0.00001f; break;
                        case "interface_curve_x": case "interface_curve_y": min=-0.3f; max=0.3f; break;
                        case "hdr_peak": min=50; max=10000; break;
                        default: return false;
                    }
                    if(value<min || value>max) return false;
                }
                return (keys.Contains("convergence") && keys.Contains("convergence_follows")) ||
                       (keys.Contains("sight_x") && keys.Contains("sight_y")) ||
                       (keys.Contains("interface_curve_x") && keys.Contains("interface_curve_y"));
            }
        }
    }
}
