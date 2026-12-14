using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;

namespace SyPlay {
    internal enum CaptureMode { Standard, Compatibility, CaptureOnly }
    internal enum Check { MissingGame, MissingReShade, Conflict, CanInstall, Update, Installed, Legacy, Blocked,
                          BadSource, RuntimePaused, CapturePaused }

    // Only the files below can be installed or removed. Never interpret a receipt as a list of paths.
    internal static class Addon {
        public const string Full = "0CEE63F9C9F13F3AC909C5B4903F4DBB4B719A7AB3B4F13B0DEAF83C814B94F7";
        public const string Full69 = "2057AD24F5AADFFA94D58DA9160B8058146E34FBFEAF08AB2C0143AF4EFC563C";
        internal const string BeforeModes = "0CEF24177F72A67FB34D81C3494DEF75850A84AEAEB832A84BD0AB1809F8052F";
        internal const string BeforeQueueReport = "05F7475235113BA9205D7B37FB1F6F6D5878167A9DB312F85C6274EFE7886E22";
        internal const string BeforeCrossQueue = "ABB586E23B75D24D424EE5CD5DF2149BF8BB39177546A5A24823A91198645C89";
        internal const string BeforeQueueAlias = "9A2F335E244D297BEEC49CFB6EA0A1E82BC2445C827A182B27F9A690EAC8F3D0";
        internal const string BeforeQueueStamp = "A45773D534DAAB5D67614737E64D63BE5733F4859E9F273DFFC29CA4B6C6DCA5";
        internal const string BeforeContinuity = "BF166CF1B0C1878A1327053E36212D149AA14ACD18D1193C55DC7D73FF0532B7";
        internal const string BeforeRename = "C11396A1D444749C3116043F761670BE940A114232DE3938AD8C3DED26B395CB";
        internal const string BeforeIndirect = "BFD2A1E83B3AC299D644AA0CD49BC4E17D19C40568FC0F84ED7F7036B3102D14";
        const string V9 = "4B7EC47DEABFDDBEBC3A5068CC83ACA842001A224EA6FEAED736A1582E6F944C";
        const string PrivateBeta1 = "85D3A8243A1292B050A1526A401B4D5975F17C8B4A958B7761EA78FEDEA0CBC7";
        const string GitHubBeta1 = "37817D35620F15C0536CF8F1730BE0DF636502702A31213BF3788059020D60EA";
        internal const string BeforeMsaa = "7D1CB9F784DB2C356F26DFC6EDB7A517E70D0F9B1788B7CCC6DF8FCC37296665";
        internal const string BeforeNativeHud = "96DB9FD1B7A3AAF977A8B4AB8043B91A2B3BA5AE2F55BA42510E465353B91238";
        internal const string BeforeDepthSurvey = "DD2CBF974D13EDCD474A57D7E97AA08323C569D24239AF2914AA26E343361AB9";
        internal const string BeforeLatePass = "BFC23C9BADF60B6A8A516C5CEFA8E184DE7BA1704075EF126B00AB9885B847F8";
        internal const string BeforeDepthOrder = "24CE3F362F99CE76F0EF208F0EDDFF9E6EC9E72068034506202338EEE81D55B1";
        static bool Upgradable(string hash) {
            return hash==BeforeMsaa || hash==BeforeNativeHud || hash==BeforeDepthSurvey ||
                   hash==BeforeLatePass || hash==BeforeDepthOrder;
        }
        public const string Name = "SyPlay3D.addon64";
        public const string Receipt = "SyPlay3D.install";
        const string OldName = "sylc_jeux3d.addon64", OldReceipt = "sylc_jeux3d_installed.json";
        const string Runtime = "dxgi.dll", Config = "ReShade.ini";
        internal const string InactiveRuntime = "SyPlay3D.dxgi.off", InactiveCapture = "SyPlay3D.capture.off";
        const string Settings = "[ADDON]\r\nDisabledAddons=Generic Depth,Effect Runtime Sync\r\n\r\n"+
            "[GENERAL]\r\nNoReloadOnInit=1\r\n\r\n[OVERLAY]\r\nTutorialProgress=4\r\n\r\n[SJ3D]\r\nBridge=main\r\n";
        static readonly string[] Hooks = {"d3d11.dll","d3d12.dll","dxgi.ini","ReShade32.dll","dinput8.dll"};
        static readonly string[] Managed = {Runtime,Config,Name,Receipt,OldName,OldReceipt,InactiveRuntime,InactiveCapture};
        static readonly string PluginHash=BuildHash();
        static readonly string IniHash=Digest(Encoding.ASCII.GetBytes(Settings));
        // Receipt signatures are shared with installed add-ons. Keep their exact bytes.
        const string CaptureHeader="SyPlay 3D v3 CaptureOnly";

        static string RuntimeHash(CaptureMode mode) { return mode==CaptureMode.Standard?Full:Full69; }
        static string RuntimePath(CaptureMode mode) { return mode==CaptureMode.Standard?AppFiles.ReShade:AppFiles.ReShade69; }
        static bool SupportsModes(string hash) {
            return hash!=null && (hash==PluginHash || hash==BeforeQueueReport ||
                hash==BeforeCrossQueue || hash==BeforeQueueAlias || hash==BeforeQueueStamp ||
                hash==BeforeContinuity || hash==BeforeIndirect || hash==BeforeRename);
        }
        static bool Current(string hash) {
            return hash==BeforeModes || SupportsModes(hash);
        }

        static string BuildHash() {
            using(var stream=Assembly.GetExecutingAssembly().GetManifestResourceStream("SyPlay3D.plugin.sha256")) {
                if(stream==null) return null;
                using(var reader=new StreamReader(stream)) return reader.ReadToEnd().Trim();
            }
        }
        static string Digest(Stream stream) {
            using(var sha=SHA256.Create()) return BitConverter.ToString(sha.ComputeHash(stream)).Replace("-","");
        }
        static string Digest(byte[] bytes) {
            using(var stream=new MemoryStream(bytes)) return Digest(stream);
        }
        public static string Hash(string path) {
            using(var stream=File.OpenRead(path)) return Digest(stream);
        }
        static bool Known(string hash) {
            return hash!=null && (Current(hash) || hash==V9 || hash==PrivateBeta1 || hash==GitHubBeta1);
        }
        static string OtherAddon(string dir) {
            return Directory.EnumerateFiles(dir,"*.addon*").FirstOrDefault(f=>
                !Games.Same(Path.GetFileName(f),Name) && !Games.Same(Path.GetFileName(f),OldName) &&
                (Games.Same(Path.GetExtension(f),".addon") || Games.Same(Path.GetExtension(f),".addon64")));
        }
        static bool PlainOrAbsent(string path) {
            try { return (File.GetAttributes(path)&(FileAttributes.ReparsePoint|FileAttributes.Directory))==0; }
            catch(FileNotFoundException) { return true; }
        }
        static string Proof(string hash,bool runtime,bool ini,CaptureMode mode=CaptureMode.Standard) {
            string header=mode==CaptureMode.CaptureOnly?CaptureHeader:"SyPlay 3D v2";
            return header+"\n"+hash+"\n"+(runtime?RuntimeHash(mode):"-")+"\n"+(ini?IniHash:"-");
        }
        // ReShade can expand the initial configuration at runtime. Never claim
        // this rewritten file for removal, or modify it when switching modes.
        static bool RecognizedSettings(string path) {
            if(new FileInfo(path).Length>1024*1024) return false;
            string ini=File.ReadAllText(path).Replace("\r\n","\n");
            // The original PowerShell installer used a mixture of LF and CRLF.
            if(ini==Settings.Replace("\r\n","\n")) return true;
            return ini.Contains("[SJ3D]\nBridge=main\n") && ini.Contains("[INPUT]\n") &&
                ini.Contains("[STYLE]\n") && ini.Contains("NoReloadOnInit=1\n") &&
                ini.Contains("DisabledAddons=Generic Depth,Effect Runtime Sync\n");
        }
        internal static bool CanChooseOnInstall(string exe) {
            string path=Path.Combine(Path.GetDirectoryName(exe),Config);
            return PlainOrAbsent(path) && (!File.Exists(path) || RecognizedSettings(path));
        }
        // Both prior beta launchers and the development script left ownership records.
        public sealed class Ownership {
            public bool RuntimeAdded, KeepConfig, CanPause;
            public bool DiagnosticUpdate;
            public CaptureMode? Mode;
            public readonly Dictionary<string,string> Files=new Dictionary<string,string>();
        }
        sealed class OldFile {
            public string name { get; set; }
            public string hash { get; set; }
        }
        sealed class OldRecord {
            public OldFile[] files { get; set; }
        }
        static bool MatchesOld(string proof,string hash) {
            try {
                var old=new JavaScriptSerializer().Deserialize<OldRecord>(proof);
                if(old==null || old.files==null || old.files.Length!=3 || old.files.Any(f=>f==null)) return false;
                return old.files.Any(f=>f.name==Runtime && f.hash==Full) &&
                       old.files.Any(f=>f.name==OldName && f.hash==hash) &&
                       old.files.Any(f=>f.name==Config && f.hash=="");
            } catch(ArgumentException) { return false; } catch(InvalidOperationException) { return false; }
        }
        public static Ownership Owned(string dir) {
            Func<string,string> at=n=>Path.Combine(dir,n);
            if(Managed.Any(n=>!PlainOrAbsent(at(n)))) return null;
            bool old=File.Exists(at(OldReceipt));
            string receipt=old?OldReceipt:Receipt, addon=old?OldName:Name, runtime=Runtime;
            if(!File.Exists(at(receipt)) || File.Exists(at(old?Receipt:OldReceipt)) ||
               File.Exists(at(old?Name:OldName)) || new FileInfo(at(receipt)).Length>4096) return null;
            var files=new Ownership();
            byte[] data=File.ReadAllBytes(at(receipt));
            string proof=Encoding.UTF8.GetString(data).TrimStart('\uFEFF');
            string hash;
            bool ini;
            var mode=CaptureMode.Standard;
            if(old) {
                if(!File.Exists(at(addon))) return null;
                hash=Hash(at(addon));
                if(!Known(hash) || !MatchesOld(proof,hash)) return null;
                files.RuntimeAdded=ini=true;
            } else if(proof.StartsWith("SyPlay 3D v1 ",StringComparison.Ordinal)) {
                hash=proof.Substring("SyPlay 3D v1 ".Length);
                if(!Known(hash)) return null;
                ini=false;
            } else {
                string[] fields=proof.Split('\n');
                if(fields.Length!=4 || !Regex.IsMatch(fields[1],@"\A[A-F0-9]{64}\z")) return null;
                hash=fields[1];
                if(fields[2]==Full69)
                    mode=fields[0]==CaptureHeader?CaptureMode.CaptureOnly:CaptureMode.Compatibility;
                files.RuntimeAdded=fields[2]==RuntimeHash(mode);
                ini=fields[3]==IniHash;
                if((ini && !files.RuntimeAdded) || proof!=Proof(hash,files.RuntimeAdded,ini,mode)) return null;
                if(mode!=CaptureMode.Standard && !SupportsModes(hash)) return null;
                // Capture reads the exact ASCII header from offset zero.
                if(mode==CaptureMode.CaptureOnly && data.Length!=proof.Length) return null;
            }
            bool runtimeOff=File.Exists(at(InactiveRuntime)), captureOff=File.Exists(at(InactiveCapture));
            bool shared=files.RuntimeAdded && OtherAddon(dir)!=null;
            bool exclusive=files.RuntimeAdded && !shared && !File.Exists(at("ReShade64.dll"));
            if(runtimeOff || captureOff) {
                // Only one component may be parked. Never claim a collision or
                // infer ownership from a filename without the matching receipt.
                if(old || !exclusive || (runtimeOff && captureOff) || (!Known(hash) && !Upgradable(hash)) ||
                   (runtimeOff && File.Exists(at(Runtime))) || (captureOff && File.Exists(at(Name)))) return null;
                if(runtimeOff) runtime=InactiveRuntime;
                if(captureOff) addon=InactiveCapture;
            }
            if(shared) {
                // Another extension now shares the runtime. Leave its host and configuration intact.
                files.RuntimeAdded=ini=false;
            }
            if(files.RuntimeAdded && File.Exists(at(runtime))) {
                if(Hash(at(runtime))!=RuntimeHash(mode)) return null;
                files.Files[runtime]=RuntimeHash(mode);
            }
            if(File.Exists(at(addon))) {
                if(Hash(at(addon))!=hash) return null;
                files.Files[addon]=hash;
            }
            bool usableConfig=false;
            if(File.Exists(at(Config))) {
                string actual=Hash(at(Config));
                if(ini && actual==IniHash) files.Files[Config]=actual;
                else files.KeepConfig=true;
                usableConfig=actual==IniHash || (exclusive && RecognizedSettings(at(Config)));
            }
            files.Files[receipt]=Digest(data);
            if(exclusive && usableConfig && (Known(hash) || Upgradable(hash)) &&
               files.Files.ContainsKey(runtime) && files.Files.ContainsKey(addon))
                files.Mode=mode;
            files.CanPause=files.Mode.HasValue && !old && Current(hash) && !runtimeOff && !captureOff;
            files.DiagnosticUpdate=!old && !runtimeOff && !captureOff && hash!=PluginHash &&
                Current(hash) && files.Files.ContainsKey(Name) &&
                (proof.StartsWith("SyPlay 3D v2\n",StringComparison.Ordinal) ||
                 proof.StartsWith(CaptureHeader+"\n",StringComparison.Ordinal));
            return files;
        }

        public static Check Inspect(string game) {
            string ignored;
            return Inspect(game,out ignored);
        }
        public static Check Inspect(string game,out string issue) {
            issue="";
            if(!Games.IsGame(game)) return Check.MissingGame;
            var dir=Path.GetDirectoryName(game);
            Func<string,string> at=n=>Path.Combine(dir,n);
            foreach(string name in Hooks.Concat(Managed)) {
                if(!PlainOrAbsent(at(name)) || (Hooks.Contains(name) && File.Exists(at(name)))) {
                    issue=name;
                    return Check.Conflict;
                }
            }
            bool runtime=File.Exists(at(Runtime));
            string runtimeHash=runtime?Hash(at(Runtime)):null;
            if(runtime && runtimeHash!=Full && runtimeHash!=Full69) { issue=Runtime; return Check.Conflict; }
            // Some existing setups keep a second copy beside the active runtime.
            if(!PlainOrAbsent(at("ReShade64.dll")) || (File.Exists(at("ReShade64.dll")) &&
                (!runtime || Hash(at("ReShade64.dll"))!=runtimeHash))) {
                issue="ReShade64.dll";
                return Check.Conflict;
            }
            if(File.Exists(at(Config))) {
                if(new FileInfo(at(Config)).Length>1024*1024) { issue=Config; return Check.Conflict; }
                string ini=File.ReadAllText(at(Config));
                if(Regex.IsMatch(ini,@"(?im)^\s*DisabledAddons\s*=.*(SyPlay|SyLC Jeux 3D|sylc_jeux3d)") ||
                   Regex.IsMatch(ini,@"(?im)^\s*Bridge\s*=(?![ \t]*main\s*$).+") ||
                   Regex.IsMatch(ini,@"(?im)^[ \t]*AddonPath[ \t]*=[ \t]*(?!\.?[\\/]*[ \t]*\r?$)\S")) return Check.Blocked;
            }
            bool legacy=File.Exists(at(OldName)), installed=File.Exists(at(Name));
            if(File.Exists(at(InactiveRuntime)) || File.Exists(at(InactiveCapture))) {
                bool runtimeOff=File.Exists(at(InactiveRuntime));
                // A previous removal may have stopped halfway. In that case
                // only the remaining authenticated files can be removed.
                if(Owned(dir)==null || !(runtimeOff?installed:runtime)) {
                    issue=runtimeOff?InactiveRuntime:InactiveCapture;
                    return Check.Conflict;
                }
                return runtimeOff?Check.RuntimePaused:Check.CapturePaused;
            }
            if(legacy || File.Exists(at(OldReceipt))) {
                if(runtime && legacy && Known(Hash(at(OldName))) && !installed && !File.Exists(at(Receipt))) return Check.Legacy;
                issue=OldName;
                return Check.Conflict;
            }
            if(installed || File.Exists(at(Receipt))) {
                if(runtime && installed && Owned(dir)!=null) {
                    var hash=Hash(at(Name));
                    if(Known(hash)) return Current(hash)?Check.Installed:Check.Legacy;
                    if(Upgradable(hash)) {
                        if(File.Exists(AppFiles.Plugin) && Hash(AppFiles.Plugin)==PluginHash) return Check.Update;
                        issue=Name;
                        return Check.BadSource;
                    }
                }
                issue=installed?Name:Receipt;
                return Check.Conflict;
            }
            if(!runtime) {
                var other=OtherAddon(dir);
                if(other!=null) { issue=Path.GetFileName(other); return Check.Conflict; }
            }
            if(!File.Exists(AppFiles.Plugin) || Hash(AppFiles.Plugin)!=PluginHash) {
                issue=Name;
                return Check.BadSource;
            }
            if(!runtime && (!File.Exists(AppFiles.ReShade) || Hash(AppFiles.ReShade)!=Full)) {
                issue="ReShade64.dll";
                return Check.BadSource;
            }
            return runtime?Check.CanInstall:Check.MissingReShade;
        }

        // Publish each checked file with a no-replace rename on the game volume.
        // The receipt goes first for recovery, dxgi.dll last so a partial setup is inactive.
        static void Publish(string dest,byte[] content,string expected) {
            if(Digest(content)!=expected) throw new InvalidDataException(Path.GetFileName(dest));
            string temp=dest+"."+Guid.NewGuid().ToString("N")+".tmp";
            bool created=false;
            try {
                using(var writer=new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None)) {
                    created=true;
                    writer.Write(content,0,content.Length);
                    writer.Flush(true);
                }
                if(Hash(temp)!=expected) throw new IOException(Path.GetFileName(dest));
                File.Move(temp,dest);
                created=false;
            } finally { if(created) File.Delete(temp); }
        }
        public static void Install(Game game,Check confirmed,CaptureMode mode=CaptureMode.Standard) {
            if((confirmed!=Check.MissingReShade && confirmed!=Check.CanInstall && confirmed!=Check.Update) ||
               (mode!=CaptureMode.Standard && confirmed!=Check.MissingReShade) ||
               !Games.StillEligible(game) || Inspect(game.Exe)!=confirmed) throw new InvalidOperationException();
            if(confirmed==Check.Update) Update(game.Exe);
            else CopyNew(game.Exe,confirmed==Check.MissingReShade,mode);
        }

        internal static void ChangeMode(Game game,Check before,CaptureMode mode,Ownership confirmed) {
            if((before!=Check.Installed && before!=Check.Update && before!=Check.Legacy &&
                before!=Check.RuntimePaused && before!=Check.CapturePaused) ||
               confirmed==null || !confirmed.Mode.HasValue || !Enum.IsDefined(typeof(CaptureMode),mode) ||
               !Games.StillEligible(game) || Inspect(game.Exe)!=before) throw new InvalidOperationException();
            if(mode==confirmed.Mode) return;
            // Preserve a rewritten or pre-existing INI byte for byte and never
            // claim it on a later uninstall, even after a legacy migration.
            Deploy(game.Exe,true,confirmed.Files.ContainsKey(Config),mode,
                before==Check.Update || before==Check.Legacy?Check.Installed:before,confirmed);
        }

        internal static string PauseFile(Check mode,bool parked) {
            if(mode==Check.RuntimePaused) return parked?InactiveRuntime:Runtime;
            if(mode==Check.CapturePaused) return parked?InactiveCapture:Name;
            throw new InvalidOperationException();
        }
        // One no-replace rename on the game volume, with no background process
        // to wait for Steam. Resuming is explicit and survives a launcher restart.
        internal static void ChangePause(Game game,Check before,Check after,Ownership confirmed) {
            bool resume=after==Check.Installed;
            Check mode=resume?before:after;
            if(confirmed==null || (!resume && (before!=Check.Installed || !confirmed.CanPause)) ||
               (mode!=Check.RuntimePaused && mode!=Check.CapturePaused) ||
               !Games.StillEligible(game) || Inspect(game.Exe)!=before) throw new InvalidOperationException();
            string dir=Path.GetDirectoryName(game.Exe);
            string source=Path.Combine(dir,PauseFile(mode,resume)), target=Path.Combine(dir,PauseFile(mode,!resume));
            WithVerifiedFiles(dir,confirmed,locks=>{
                if(!confirmed.Files.ContainsKey(PauseFile(mode,resume)) || !PlainOrAbsent(target))
                    throw new InvalidOperationException();
                File.Move(source,target);
            });
        }
        // Existing captures still work. Do not block play or resuming a paused
        // game just to obtain additional capture options.
        internal static void UpdateDiagnostics(Game game,Ownership confirmed) {
            if(confirmed==null || !confirmed.DiagnosticUpdate || !Games.StillEligible(game) ||
               Inspect(game.Exe)!=Check.Installed) throw new InvalidOperationException();
            Update(game.Exe,confirmed);
        }
        // Upgrade only the identified capture pair. Keep the original ownership
        // of ReShade and its INI, including any edits made since installation.
        static void Update(string exe,Ownership confirmed=null) {
            string dir=Path.GetDirectoryName(exe), plugin=Path.Combine(dir,Name), receipt=Path.Combine(dir,Receipt);
            var owned=Owned(dir);
            if(owned==null || !owned.Files.ContainsKey(Name) || !owned.Files.ContainsKey(Receipt))
                throw new InvalidOperationException();
            if(confirmed==null ? !Upgradable(owned.Files[Name]) :
                !owned.DiagnosticUpdate || owned.Files.Count!=confirmed.Files.Count ||
                owned.Files.Except(confirmed.Files).Any()) throw new InvalidOperationException();
            string previous=owned.Files[Name];
            string proof=File.ReadAllText(receipt);
            if(!proof.StartsWith("SyPlay 3D v2\n"+previous+"\n",StringComparison.Ordinal) &&
               !proof.StartsWith(CaptureHeader+"\n"+previous+"\n",StringComparison.Ordinal))
                throw new InvalidOperationException();
            var next=Encoding.ASCII.GetBytes(proof.Replace(previous,PluginHash));
            var bytes=File.ReadAllBytes(AppFiles.Plugin);
            string suffix="."+Guid.NewGuid().ToString("N")+".bak";
            bool movedPlugin=false, movedReceipt=false, addedPlugin=false, addedReceipt=false;
            try {
                using(var cap=File.Open(plugin,FileMode.Open,FileAccess.Read,FileShare.Delete))
                using(var record=File.Open(receipt,FileMode.Open,FileAccess.Read,FileShare.Delete)) {
                    if(Digest(cap)!=previous || Digest(record)!=owned.Files[Receipt] ||
                       Digest(bytes)!=PluginHash || Digest(Encoding.UTF8.GetBytes(proof))!=owned.Files[Receipt] ||
                       (File.GetAttributes(plugin)&FileAttributes.ReadOnly)!=0 ||
                       (File.GetAttributes(receipt)&FileAttributes.ReadOnly)!=0) throw new InvalidOperationException();
                    File.Move(plugin,plugin+suffix);
                    movedPlugin=true;
                    File.Move(receipt,receipt+suffix);
                    movedReceipt=true;
                }
                Publish(receipt,next,Digest(next));
                addedReceipt=true;
                Publish(plugin,bytes,PluginHash);
                addedPlugin=true;
                if(Inspect(exe)!=Check.Installed) throw new InvalidOperationException();
            } catch {
                if(addedPlugin && Hash(plugin)==PluginHash) File.Delete(plugin);
                if(addedReceipt && Hash(receipt)==Digest(next)) File.Delete(receipt);
                if(movedReceipt) File.Move(receipt+suffix,receipt);
                if(movedPlugin) File.Move(plugin+suffix,plugin);
                throw;
            }
            File.Delete(receipt+suffix);
            File.Delete(plugin+suffix);
        }
        internal static void CopyNew(string exe,bool runtime,CaptureMode mode=CaptureMode.Standard) {
            string dir=Path.GetDirectoryName(exe);
            bool ini=runtime && !File.Exists(Path.Combine(dir,Config));
            if(!Enum.IsDefined(typeof(CaptureMode),mode) ||
               (mode!=CaptureMode.Standard && (!runtime || !CanChooseOnInstall(exe))))
                throw new InvalidOperationException();
            Deploy(exe,runtime,ini,mode,Check.Installed,null);
        }
        static void Deploy(string exe,bool runtime,bool ini,CaptureMode mode,Check expected,Ownership previous) {
            string dir=Path.GetDirectoryName(exe);
            string dll=expected==Check.RuntimePaused?InactiveRuntime:Runtime;
            string plugin=expected==Check.CapturePaused?InactiveCapture:Name;
            byte[] capture=File.ReadAllBytes(AppFiles.Plugin);
            byte[] host=runtime?File.ReadAllBytes(RuntimePath(mode)):null;
            if(Digest(capture)!=PluginHash || (runtime && Digest(host)!=RuntimeHash(mode)))
                throw new InvalidDataException();
            var receipt=Encoding.ASCII.GetBytes(Proof(PluginHash,runtime,ini,mode));
            var installed=new Stack<KeyValuePair<string,string>>();
            var parked=new Stack<string>();
            string suffix="."+Guid.NewGuid().ToString("N")+".bak";
            Action<string,byte[],string> add=(name,bytes,hash)=>{
                string dest=Path.Combine(dir,name);
                Publish(dest,bytes,hash);
                installed.Push(new KeyValuePair<string,string>(dest,hash));
            };
            // While switching, lock the exact files the user approved. Park the
            // active DLL first and publish it last, preserving any explicit pause.
            Action<List<FileStream>> replace=locks=>{
                if(previous!=null) {
                    bool legacy=previous.Files.ContainsKey(OldReceipt);
                    foreach(var name in new[]{dll,legacy?OldName:plugin,legacy?OldReceipt:Receipt}) {
                        string path=Path.Combine(dir,name);
                        File.Move(path,path+suffix);
                        parked.Push(path);
                    }
                }
                add(Receipt,receipt,Digest(receipt));
                if(ini && previous==null) add(Config,Encoding.ASCII.GetBytes(Settings),IniHash);
                add(plugin,capture,PluginHash);
                if(runtime) add(dll,host,RuntimeHash(mode));
                var result=Owned(dir);
                if(result==null || Inspect(exe)!=expected ||
                   ((previous!=null || ini || mode!=CaptureMode.Standard) && result.Mode!=mode))
                    throw new InvalidOperationException();
            };
            try {
                if(previous==null) replace(null);
                else WithVerifiedFiles(dir,previous,replace,true);
            } catch {
                try {
                    foreach(var file in installed) {
                        if(!PlainOrAbsent(file.Key) || !File.Exists(file.Key) || Hash(file.Key)!=file.Value) continue;
                        File.Delete(file.Key);
                    }
                } finally {
                    foreach(var path in parked)
                        if(PlainOrAbsent(path) && !File.Exists(path)) File.Move(path+suffix,path);
                }
                throw;
            }
            foreach(var path in parked) File.Delete(path+suffix);
        }

        // Lock and recheck all files before removing a single one. Retain the receipt
        // until the end so a partial cleanup can be retried after closing a busy file.
        public static void Remove(Game game,Ownership confirmed) {
            if(confirmed==null || !Games.StillEligible(game)) throw new InvalidOperationException();
            WithVerifiedFiles(Path.GetDirectoryName(game.Exe),confirmed,locks=>{
                foreach(var stream in locks) File.Delete(stream.Name);
            });
        }
        static void WithVerifiedFiles(string dir,Ownership confirmed,Action<List<FileStream>> action,bool keepIni=false) {
            var owned=Owned(dir);
            if(owned==null || owned.Mode!=confirmed.Mode || owned.CanPause!=confirmed.CanPause || owned.Files.Count!=confirmed.Files.Count ||
               owned.Files.Except(confirmed.Files).Any()) throw new InvalidOperationException();
            var locks=new List<FileStream>();
            try {
                foreach(var file in owned.Files.OrderBy(f=>f.Key==Receipt || f.Key==OldReceipt?2:f.Key==Runtime?0:1)) {
                    if(keepIni && file.Key==Config) continue;
                    string path=Path.Combine(dir,file.Key);
                    if(!PlainOrAbsent(path) || (File.GetAttributes(path)&FileAttributes.ReadOnly)!=0)
                        throw new IOException(file.Key);
                    var stream=File.Open(path,FileMode.Open,FileAccess.Read,FileShare.Delete);
                    locks.Add(stream);
                    if(Digest(stream)!=file.Value) throw new InvalidOperationException();
                }
                action(locks);
            } finally {
                foreach(var stream in locks) stream.Dispose();
            }
        }
    }
}
