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
using System.Windows;
using System.Windows.Media;
using Microsoft.Win32;

namespace SyPlay {
    // What a cover shows, read once away from the window (Library.cs).
    internal sealed class Painting {
        public ImageSource Cover, Icon;
        public Color Shade;
    }

    // What a cover says of the 3D in its game: none there; there, and never seen yet; built from the depth; the game's own
    // two eyes. Or that the large button updates before it plays.
    internal enum Sign { None, Untried, Depth, TwoEyes, Update }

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
        public List<string> Choices;
        public bool Restricted;
        public bool Cyberpunk { get { return SteamId=="1091500" && Games.Same(Path.GetFileName(Exe),"Cyberpunk2077.exe"); } }
        public bool Official { get; private set; }
        public bool Local { get; private set; }
        public bool Eligible { get { return Choices.Contains(Exe) && !Restricted; } }
        public string Source { get; private set; }          // the store it comes from, in the player's language
        public string Spoken { get { return Title+", "+Detail+(String.IsNullOrEmpty(SignText) ? "" : ", "+SignText)+(Waiting ? ", "+waiting : ""); } }
        internal bool Asked;                                // its pictures are read, or being read
        Painting painting;
        internal Painting Painting { get { return painting; } set { painting=value; Say(); } }
        public ImageSource Cover { get { return painting==null ? null : painting.Cover; } }
        public ImageSource Icon { get { return painting==null || painting.Cover!=null ? null : painting.Icon; } }
        // Its colour, a little lighter at the top.
        public Brush Shade { get {
            var colour=painting==null ? Color.FromRgb(0x17,0x23,0x35) : painting.Shade;
            var brush=new LinearGradientBrush(Color.Multiply(colour,1.25f),Color.Multiply(colour,.6f),90);
            brush.GradientStops[0].Color=Opaque(brush.GradientStops[0].Color);
            brush.GradientStops[1].Color=Opaque(brush.GradientStops[1].Color);
            brush.Freeze();
            return brush;
        } }
        static Color Opaque(Color colour) { colour.A=255; return colour; }
        // Seen, not verified: the state line says whether it can play.
        public Sign Sign { get; private set; }
        public string SignText { get; private set; }
        public bool Waiting { get; private set; }           // a later capture is there for it, and it plays without
        string waiting;
        internal void Say() { if(PropertyChanged!=null) PropertyChanged(this,new PropertyChangedEventArgs("")); }
        public string Detail { get; set; }
        public string Tip { get; private set; }
        public string HideLabel { get; private set; }
        public override string ToString() { return Title; }
        internal void ReadProfiles(string folder,bool unique) {
            Official=Eligible && !Standalone && ProfileCatalog.IsOfficial(SteamId,Exe,AppFiles.Profiles);
            Local=Eligible && unique && ProfileCatalog.HasLocal(ProfileName,folder);
        }
        // `saved`: what the player set for it, and what was seen of its two eyes; null, nothing yet.
        public void Describe(bool fr,bool useLocal,Preferences saved) {
            Source=Standalone ? Locale.Text("Outside Steam",fr) : "Steam";
            bool official=Official;
            bool local=Eligible && Local;
            bool eyes=Eligible && saved!=null && ReliefRoute.Eyes(saved,Exe), seen=eyes && saved.Views.Seen(Exe);
            Detail=Locale.Text(Restricted ? "Protected, no 3D" : !Eligible ? "No 64-bit program" :
                official ? "Verified profile" : seen ? "Tested on this PC" : local ? "Learned on this PC" : "Not tested yet",fr);
            bool behind=false;
            Sign=!Eligible || !Addon.Beside(Exe,out behind) ? Sign.None : eyes && behind ? Sign.Update :
                seen ? Sign.TwoEyes : !eyes && (official || local) ? Sign.Depth : Sign.Untried;
            SignText=Sign==Sign.None ? "" : Locale.Text(Sign==Sign.Update ? "Update" : Sign==Sign.TwoEyes ? "Native 3D" : Sign==Sign.Depth ? "3D" : "3D to try",fr);
            Waiting=Sign!=Sign.None && Sign!=Sign.Update && behind;
            waiting=Locale.Text("Capture add-on update available",fr);
            string note=official ? (Locale.Text("Profile verified by the author of SyPlay3D.",fr)) : "";
            if(local) {
                if(official) note+="\n";
                note+=Locale.Text("Profile learned on this PC by AutoCalibrate.",fr);
                note+=useLocal ? (Locale.Text(" Local settings enabled.",fr)) :
                                 (Locale.Text(" Local settings disabled.",fr));
            }
            Tip=Title+(note.Length==0?"":"\n"+note)+"\n"+(Exe??Root);
            HideLabel=String.Format(Locale.Text("Hide {0} from the library",fr),Title);
            Say();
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
        // The search for covers was answered, or declined: the library offers it no more by itself.
        public bool CoversAsked { get; set; }
        // The window, as it was left.
        public int Width { get; set; }
        public int Height { get; set; }
        public bool Maximized { get; set; }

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

        // Folders of an engine or a studio, which say nothing of the game.
        static readonly Regex Nameless=new Regex(
            @"(?i)^(?:Binaries|bin|bin64|x64|win64|winGDK|retail|release|work|game|content|engine|build|app|data)$");
        // The name of a game's folder; for a nameless one, the folder it was installed in.
        internal static string Called(string dir,string selected) {
            string name=Path.GetFileName(dir);
            if(!Nameless.IsMatch(name)) return name;
            string under=selected.TrimEnd('\\')+"\\";
            if(dir.StartsWith(under,StringComparison.OrdinalIgnoreCase)) {
                string top=dir.Substring(under.Length).Split('\\')[0];
                if(!Nameless.IsMatch(top)) return top;
            }
            for(var p=new DirectoryInfo(dir).Parent;p!=null && p.Parent!=null;p=p.Parent)
                if(!Nameless.IsMatch(p.Name)) return p.Name;
            return name;
        }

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
                    Probe(dir,Called(dir,selected),LocalKey(dir),standalone:true,recursive:installation);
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
        // Where Steam says it is, for this player then for the PC, and its usual place.
        internal static List<string> SteamRoots() {
            var roots=new List<string>();
            foreach(string key in new[]{@"HKEY_CURRENT_USER\Software\Valve\Steam",
                                       @"HKEY_LOCAL_MACHINE\SOFTWARE\WOW6432Node\Valve\Steam"}) Try(()=>{
                var root=Registry.GetValue(key,key.StartsWith("HKEY_CURRENT_USER")?"SteamPath":"InstallPath",null) as string;
                if(!String.IsNullOrWhiteSpace(root)) roots.Add(root.Replace('/','\\'));
            });
            roots.Add(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86),"Steam"));
            return roots;
        }
        // Steam's own program, which can be told the arguments of a game. "" when it is not found.
        internal static string SteamProgram() {
            string found="";
            foreach(string root in SteamRoots()) Try(()=>{
                string program=Path.Combine(root,"steam.exe");
                if(found=="" && File.Exists(program)) found=program;
            });
            return found;
        }
        public static List<Game> Discover(string[] folders,CancellationToken cancel,string[] gameFolders=null) {
            var games=new Games(cancel);
            foreach(string root in SteamRoots()) Try(()=>games.SteamIn(root));
            foreach(string folder in folders) games.AddFolder(folder);
            // Parent registrations take priority over overlapping subfolders.
            if(gameFolders!=null)
                foreach(var folder in gameFolders.Where(f=>!String.IsNullOrWhiteSpace(f)).OrderBy(f=>f.Length))
                    games.AddGames(folder);
            return games.List();
        }
    }
}
