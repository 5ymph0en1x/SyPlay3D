using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;
using Microsoft.Win32;

namespace SyPlay {
    internal sealed class Game : INotifyPropertyChanged {
        public event PropertyChangedEventHandler PropertyChanged;
        public string Title { get; set; }
        public string Exe { get; set; }
        public string Root, SteamId, FolderId;
        public bool Standalone { get { return FolderId!=null; } }
        public string Key { get { return FolderId ?? SteamId; } }
        // Keep preferences per installation, calibration and shortcuts per EXE.
        public string ProfileName { get { return Standalone ? Games.LocalKey(Exe) : Path.GetFileName(Exe); } }
        public string ShortcutId { get { return Standalone ? ProfileName : SteamId; } }
        string source;
        public List<string> Choices;
        public bool Restricted;
        public bool Cyberpunk { get { return SteamId=="1091500" && Games.Same(Path.GetFileName(Exe),"Cyberpunk2077.exe"); } }
        public bool Official { get; private set; }
        public bool Local { get; private set; }
        public bool Eligible { get { return Choices.Contains(Exe) && !Restricted; } }
        public string Origin { get { return source+Path.GetPathRoot(Root).TrimEnd('\\')+"   ·   "+(Path.GetFileName(Exe) ?? "Steam "+SteamId); } }
        public string Detail { get; set; }
        public string Tint { get; set; }
        public string Tip { get; private set; }
        public string HideLabel { get; private set; }
        public override string ToString() { return Title; }
        internal void ReadProfiles(string folder,bool unique) {
            Official=Eligible && !Standalone && ProfileCatalog.IsOfficial(SteamId,Exe,AppFiles.Profiles);
            Local=Eligible && unique && ProfileCatalog.HasLocal(ProfileName,folder);
        }
        public void Describe(bool fr,bool useLocal) {
            source=Standalone ? Locale.Text("Non-Steam",fr)+"   ·   " : "Steam   ·   ";
            bool official=Official;
            bool local=Eligible && Local;
            Detail=Restricted ? (Locale.Text("Listed only",fr)) :
                !Eligible ? (Locale.Text("No x64 EXE",fr)) :
                official ? (Locale.Text("Official",fr)) : local ? "Local" : (Locale.Text("Unverified",fr));
            Tint=!Eligible ? "#9DAEC3" : official ? "#73F0D8" : local ? "#99C8FF" : "#FFD199";
            string note=official ? (Locale.Text("Profile verified by the author of SyPlay3D.",fr)) : "";
            if(local) {
                if(official) note+="\n";
                note+=Locale.Text("Profile learned on this PC by AutoCalibrate.",fr);
                note+=useLocal ? (Locale.Text(" Local settings enabled.",fr)) :
                                 (Locale.Text(" Local settings disabled.",fr));
            }
            Tip=note.Length==0?Exe:note+"\n"+Exe;
            HideLabel=String.Format(Locale.Text("Hide {0} from the library",fr),Title);
            if(PropertyChanged!=null) PropertyChanged(this,new PropertyChangedEventArgs(""));
        }
    }

    // Keep Steam AppIDs intact and namespace manually scanned folders. A stored path can only select one
    // of the executables discovered again in that game's current directory.
    public sealed class LibrarySettings {
        public string Selected { get; set; }
        public string Language { get; set; }
        public List<string> Folders { get; set; }
        // Never interpret a missing Steam library as permission to scan loose files.
        public List<string> GameFolders { get; set; }
        // Steam AppID or local installation key. A folder may supply many games.
        public List<string> HiddenGames { get; set; }
        public Dictionary<string,Preferences> Profiles { get; set; }

        public LibrarySettings() {
            Folders=new List<string>();
            GameFolders=new List<string>();
            HiddenGames=new List<string>();
            Profiles=new Dictionary<string,Preferences>();
        }
        public static LibrarySettings Load(string path,Preferences legacy) {
            try {
                if(File.Exists(path)) {
                    var data=new JavaScriptSerializer().Deserialize<LibrarySettings>(File.ReadAllText(path));
                    if(data!=null && data.Folders!=null && data.GameFolders!=null && data.Profiles!=null &&
                       (data.Language=="fr" || data.Language=="en")) {
                        if(data.HiddenGames==null) data.HiddenGames=new List<string>();
                        return data;
                    }
                }
            } catch(ArgumentException) {} catch(InvalidOperationException) {}
            var lib=new LibrarySettings{Language=legacy.Language};
            if(!String.IsNullOrEmpty(legacy.Game)) {
                lib.Selected="1091500";
                lib.Profiles["1091500"]=legacy;
            }
            return lib;
        }
        internal bool RememberFolder(string path) {
            var steam=Games.LibraryAt(path);
            var root=steam ?? Games.LocalFolder(path);
            if(root==null) return false;
            var list=steam!=null ? Folders : GameFolders;
            if(!list.Any(x=>Games.Same(x,root))) list.Add(root);
            return true;
        }
        internal Preferences For(Game game,Preferences previous) {
            Preferences p;
            if(!Profiles.TryGetValue(game.Key,out p) || p==null || p.Strength<1 || p.Strength>40) {
                p=new Preferences{Target=previous.Target,TargetEdid=previous.TargetEdid,Format=previous.Format,AutoCalibrate=!game.Official};
                // Glasses are an explicit choice for each game.
                if(p.Format=="sequential") p.Format="anaglyph";
                Profiles[game.Key]=p;
            }
            p.Game=game.Exe;
            p.Language=Language;
            Selected=game.Key;
            return p;
        }
        public void Save(string path) { Preferences.Write(path,this); }
    }

    internal sealed class Games {
        const string CpPath=@"bin\x64\Cyberpunk2077.exe";
        const string PreyPath=@"Binaries\Danielle\x64\Release\Prey.exe";
        readonly Dictionary<string,Game> entries=new Dictionary<string,Game>(StringComparer.OrdinalIgnoreCase);
        readonly HashSet<string> visited=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        readonly HashSet<string> discovered=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        readonly CancellationToken cancel;
        public Games(CancellationToken token=default(CancellationToken)) { cancel=token; }
        public List<Game> List() {
            return entries.Values.OrderByDescending(g=>g.Eligible && ProfileCatalog.Listed(g.SteamId,g.Exe))
                .ThenBy(g=>g.Title,StringComparer.CurrentCultureIgnoreCase).ThenBy(g=>g.Exe).ToList();
        }
        public static bool Same(string a,string b) { return String.Equals(a,b,StringComparison.OrdinalIgnoreCase); }
        static readonly Regex Tools=new Regex(
            @"(?i)^(unins|uninst|setup|install|vc_redist|vcredist|dxsetup|dxcpl|crash|unitycrash|report|redprelauncher|launcher|restart|7za|easyanticheat|start_protected_game|battleye|bootstrap|dotnet|ue4prereq|ueprereq|rapidcrc|crs-|sj3d_|syplay3d)|(?:crashreport|webhelper|installer|updater|errorreport|patcher|helper|handler|configurator|dedicatedserver|redist|service|downloader|anticheat|\.profile|benchmarktool|launcher)(?:64)?$");
        static readonly Regex Excluded=new Regex(
            @"(?i)^(?:Engine|Extras|Redistributables|_?Redist|_CommonRedist|DirectXRedist|Support|Launcher|Prerequisites|__Installer|CrashReporter|Mods|.*_Data|node_modules|.*Packages|xpak_cache|movies|textures|audio|shaders|localization|pak|paks|videos|sound|archives?|streamingassets|screenshots)$");
        static readonly Regex Protected=new Regex(
            @"(?i)easyanticheat|easy_anti_cheat|battleye|beservice|start_protected_game|eadesktopanticheat|eaanticheat|ricochet|^cod\.exe$|^vgk\.|vanguard|anti.cheat|anticheat");
        public static bool Candidate(string path) {
            if(String.IsNullOrWhiteSpace(path) || !Path.IsPathRooted(path) || !Same(Path.GetExtension(path),".exe")) return false;
            var name=Path.GetFileNameWithoutExtension(path);
            return name.Length>0 && !name.StartsWith("-") && !Tools.IsMatch(name);
        }
        public static bool IsGame(string path) { return Candidate(path) && File.Exists(path); }
        // Read a DOS/PE header only. No library or game code is loaded.
        static bool Is64(string path) {
            bool yes=false;
            Try(()=>{
                using(var f=new BinaryReader(File.Open(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite))) {
                    if(f.BaseStream.Length<64 || f.ReadUInt16()!=0x5a4d) return;
                    f.BaseStream.Position=60;
                    int offset=f.ReadInt32();
                    if(offset<64 || offset>f.BaseStream.Length-6) return;
                    f.BaseStream.Position=offset;
                    yes=f.ReadUInt32()==0x4550 && f.ReadUInt16()==0x8664;
                }
            });
            return yes;
        }
        static void Try(Action action) {
            try { action(); }
            catch(IOException) {} catch(UnauthorizedAccessException) {} catch(System.Security.SecurityException) {}
            catch(ArgumentException) {} catch(NotSupportedException) {}
        }
        static string[] Paths(string dir,string pattern,bool dirs) {
            string[] result=null;
            Try(()=>result=dirs?Directory.GetDirectories(dir,pattern):Directory.GetFiles(dir,pattern));
            return result ?? new string[0];
        }
        static bool Plain(string path) {
            bool ok=false;
            Try(()=>ok=(File.GetAttributes(path)&FileAttributes.ReparsePoint)==0);
            return ok;
        }
        static string Text(string file) {
            return new FileInfo(file).Length<=4*1024*1024 ? File.ReadAllText(file) : "";
        }
        static string Field(string text,string key) {
            return Regex.Match(text,"\""+key+"\"\\s*\"([^\"]+)\"",RegexOptions.IgnoreCase).Groups[1].Value;
        }
        static string Child(string root,string relative) {
            if(String.IsNullOrWhiteSpace(relative) || relative=="." || relative==".." ||
               relative.TrimEnd(' ','.')!=relative || Path.IsPathRooted(relative)) return null;
            var prefix=Path.GetFullPath(root).TrimEnd('\\')+"\\";
            string path=Path.GetFullPath(Path.Combine(prefix,relative));
            return path.StartsWith(prefix,StringComparison.OrdinalIgnoreCase) ? path : null;
        }
        static int Rank(string path,string root) {
            if(path.EndsWith("\\"+CpPath,StringComparison.OrdinalIgnoreCase) ||
               path.EndsWith("\\"+PreyPath,StringComparison.OrdinalIgnoreCase)) return 200;
            var name=Path.GetFileNameWithoutExtension(path);
            int score=Regex.IsMatch(path,@"(?i)\\Binaries\\(?:Win64|WinGDK)\\")?60:0;
            if(name.EndsWith("-Shipping",StringComparison.OrdinalIgnoreCase)) score+=40;
            if(Same(name.Replace(" ",""),Path.GetFileName(root).Replace(" ",""))) score+=20;
            if(Regex.IsMatch(path,@"(?i)\\(?:x64|win64|bin|retail)\\")) score+=12;
            return score;
        }

        // Descend into game code, never through junctions or asset trees.
        void Probe(string root,string title,string id,bool standalone=false,bool recursive=true) {
            cancel.ThrowIfCancellationRequested();
            if(String.IsNullOrEmpty(root) || !Directory.Exists(root) || !Plain(root) || entries.ContainsKey(id)) return;
            root=Path.GetFullPath(root).TrimEnd('\\');
            var candidates=new List<FileInfo>();
            bool blocked=standalone && root.Split('\\').Any(leaf=>Protected.IsMatch(leaf));
            var pending=new Stack<string>();
            pending.Push(root);
            while(pending.Count>0) {
                cancel.ThrowIfCancellationRequested();
                var dir=pending.Pop();
                foreach(string child in Paths(dir,"*",true)) {
                    var leaf=Path.GetFileName(child);
                    if(Protected.IsMatch(leaf)) { blocked=true; continue; }
                    if(!Scannable(child)) continue;
                    if(Same(leaf,"Content") && Directory.Exists(Path.Combine(dir,"Binaries"))) continue;
                    if(recursive) pending.Push(child);
                }
                foreach(var path in Paths(dir,"*.exe",false)) {
                    cancel.ThrowIfCancellationRequested();
                    if(Protected.IsMatch(Path.GetFileName(path))) blocked=true;
                    if(Candidate(path) && Plain(path)) Try(()=>{var f=new FileInfo(path); if(f.Exists) candidates.Add(f);});
                }
            }
            var files=candidates.OrderByDescending(f=>Rank(f.FullName,root))
                .ThenByDescending(f=>f.Length).ThenBy(f=>f.FullName).Select(f=>f.FullName).ToList();
            var usable=files.Where(Is64).ToList();
            if(String.IsNullOrWhiteSpace(title)) title=Path.GetFileName(root);
            var exe=usable.FirstOrDefault() ?? files.FirstOrDefault();
            if(standalone && (exe==null || discovered.Contains(exe) || usable.Any(discovered.Contains))) return;
            discovered.UnionWith(files);
            entries.Add(id,new Game{Root=root,Title=Regex.Replace(title,@"\s+"," ").Trim(),
                SteamId=standalone ? null : id,FolderId=standalone ? id : null,
                Exe=exe,Choices=usable,Restricted=blocked});
        }

        internal static string LocalKey(string path) {
            var bytes=Encoding.UTF8.GetBytes(Path.GetFullPath(path).TrimEnd('\\').ToUpperInvariant());
            using(var sha=SHA256.Create())
                return "local-"+BitConverter.ToString(sha.ComputeHash(bytes),0,16).Replace("-","");
        }
        internal static string LocalFolder(string path) {
            if(String.IsNullOrWhiteSpace(path) || !Regex.IsMatch(path,@"^[A-Za-z]:[\\/]")) return null;
            string root=null;
            Try(()=>{
                var selected=new DirectoryInfo(Path.GetFullPath(path).TrimEnd('\\')+"\\");
                if(!selected.Exists || selected.Parent==null || LibraryAt(path)!=null) return;
                for(var p=selected;p.Parent!=null;p=p.Parent)
                    if(!Plain(p.FullName) || Same(p.Name,"steamapps")) return;
                root=selected.FullName.TrimEnd('\\');
            });
            return root;
        }
        static bool Scannable(string path) {
            var leaf=Path.GetFileName(path);
            return !leaf.StartsWith(".") && !Same(leaf,"steamapps") && !Excluded.IsMatch(leaf) && Plain(path);
        }
        static readonly Regex CodeDir=new Regex(
            @"(?i)^(?:Binaries|bin|bin64|x64|win64|winGDK|retail|release)$");

        // A selection may contain many installations. Stop at each game's
        // boundary so its bootstrap and rendering EXEs share the same picker.
        public void AddGames(string path) {
            cancel.ThrowIfCancellationRequested();
            string selected=LocalFolder(path);
            if(selected==null) return;
            var pending=new Stack<string>();
            pending.Push(selected);
            while(pending.Count>0) {
                cancel.ThrowIfCancellationRequested();
                string dir=pending.Pop();
                if(!visited.Add(dir) || !Plain(dir)) continue;
                var children=Paths(dir,"*",true);
                var executables=Paths(dir,"*.exe",false);
                bool direct=executables.Any(p=>Candidate(p) && Plain(p));
                bool installation=children.Any(d=>Protected.IsMatch(Path.GetFileName(d))) ||
                    executables.Any(p=>Protected.IsMatch(Path.GetFileName(p))) ||
                    children.Any(d=>CodeDir.IsMatch(Path.GetFileName(d)) && Plain(d)) ||
                    ((direct || children.Any(d=>Same(Path.GetFileName(d),"Engine"))) &&
                     children.Any(d=>Scannable(d) && Directory.Exists(Path.Combine(d,"Binaries"))));
                // A loose executable beside several game folders must not
                // absorb all their renderers into its executable submenu.
                if(direct || installation)
                    Probe(dir,null,LocalKey(dir),standalone:true,recursive:installation);
                if(installation) continue;
                foreach(var child in children)
                    if(Scannable(child)) pending.Push(child);
            }
        }

        public void SteamIn(string root) {
            if(String.IsNullOrWhiteSpace(root)) return;
            Try(()=>ReadLibrary(root));
            Try(()=>{
                foreach(Match m in Regex.Matches(Text(Path.Combine(root,@"steamapps\libraryfolders.vdf")),
                                                @"""(?:path|\d+)""\s+""([^""]+)""")) {
                    string dir=m.Groups[1].Value.Replace(@"\\",@"\");
                    if(Path.IsPathRooted(dir) && !dir.StartsWith(@"\\")) Try(()=>ReadLibrary(dir));
                }
            });
        }

        void ReadLibrary(string root,string only=null) {
            cancel.ThrowIfCancellationRequested();
            var apps=Path.GetFullPath(Path.Combine(root,"steamapps"));
            if(!visited.Add(apps) || !Directory.Exists(apps) || !Plain(apps)) return;
            var common=Path.Combine(apps,"common");
            if(!Directory.Exists(common) || !Plain(common)) return;
            foreach(var manifest in Paths(apps,"appmanifest_"+(only??"*")+".acf",false)) Try(()=>{
                var match=Regex.Match(Path.GetFileName(manifest),@"^appmanifest_([1-9]\d*)\.acf$",RegexOptions.IgnoreCase);
                uint number;
                if(!match.Success || !UInt32.TryParse(match.Groups[1].Value,out number) || !Plain(manifest)) return;
                string id=match.Groups[1].Value, text=Text(manifest);
                string folder=Field(text,"installdir"),name=Field(text,"name");
                if(folder!=Path.GetFileName(folder) || (Field(text,"appid")!="" && Field(text,"appid")!=id)) return;
                int flags;
                if(Int32.TryParse(Field(text,"StateFlags"),out flags) && (flags&4)==0) return;
                if(id=="228980" || Regex.IsMatch(name,@"(?i)^(3DMark|OCCT|ComboBench|SteamVR|Steamworks Common Redistributables)$|Benchmark Tool$|Dedicated Server$")) return;
                Probe(Child(common,folder),name,id);
            });
        }

        // Repeat detection after the confirmation dialog. A library may have
        // moved, been updated, or acquired a protection since the last scan.
        internal static bool StillEligible(Game game) {
            if(game==null || !game.Eligible) return false;
            var fresh=new Games();
            if(game.Standalone) {
                var dir=LocalFolder(game.Root);
                if(dir==null || !Same(LocalKey(dir),game.Key)) return false;
                fresh.AddGames(dir);
            } else {
                if(game.SteamId==null || !Regex.IsMatch(game.SteamId,@"^[1-9]\d*$")) return false;
                string root=LibraryAt(game.Root);
                if(root==null) return false;
                fresh.ReadLibrary(root,game.SteamId);
            }
            Game match;
            return fresh.entries.TryGetValue(game.Key,out match) && !match.Restricted &&
                Same(match.Root,game.Root) && match.Choices.Contains(game.Exe);
        }

        // Accept a library, steamapps, common, or a folder inside a Steam
        // installation. Steam registrations only ever read manifests.
        public static string LibraryAt(string path) {
            if(String.IsNullOrWhiteSpace(path) || !Directory.Exists(path)) return null;
            var selected=new DirectoryInfo(path);
            for(var p=selected;p!=null;p=p.Parent) {
                if(Same(p.Name,"steamapps") && p.Parent!=null &&
                   Directory.Exists(Path.Combine(p.FullName,"common"))) return p.Parent.FullName;
            }
            if(Directory.Exists(Path.Combine(selected.FullName,@"steamapps\common"))) return selected.FullName;
            return null;
        }
        public void AddFolder(string path) {
            Try(()=>{
                var root=LibraryAt(path);
                if(root!=null) ReadLibrary(root);
            });
        }
        public static List<Game> Discover(string[] folders,CancellationToken cancel,string[] gameFolders=null) {
            var games=new Games(cancel);
            foreach(string key in new[]{@"HKEY_CURRENT_USER\Software\Valve\Steam",
                                       @"HKEY_LOCAL_MACHINE\SOFTWARE\WOW6432Node\Valve\Steam"}) Try(()=>{
                var root=Registry.GetValue(key,key.StartsWith("HKEY_CURRENT_USER")?"SteamPath":"InstallPath",null) as string;
                if(!String.IsNullOrWhiteSpace(root)) games.SteamIn(root.Replace('/','\\'));
            });
            games.SteamIn(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86),"Steam"));
            foreach(string folder in folders) games.AddFolder(folder);
            // Parent registrations take priority over overlapping subfolders.
            if(gameFolders!=null)
                foreach(var folder in gameFolders.Where(f=>!String.IsNullOrWhiteSpace(f)).OrderBy(f=>f.Length))
                    games.AddGames(folder);
            return games.List();
        }
    }
}
