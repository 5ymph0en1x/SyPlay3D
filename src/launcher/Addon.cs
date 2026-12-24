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
        // Shipped until 0.5.21: still recognised beside a game, and replaced by the next one.
        public const string Full69 = "2057AD24F5AADFFA94D58DA9160B8058146E34FBFEAF08AB2C0143AF4EFC563C";
        public const string Full691 = "DF86E94E6ED75C8CC19866A33064CA6467E6122F8BCDB595F8D234241540852B";
        internal const string Release057 = "0FAF59D741F1680554241A7FB2AE88F18D2C30B75A8FC536B487EB87FAF4238D";
        // 0.5.16: whole views, the pointer not yet carried across a window larger than the screen.
        internal const string Release0516 = "350200F926861E32D626C6326EFB47D59EBF92E98783ECE8D9398BF66F5EA55A";
        internal const string Release0517 = "9B8B8D72BF9211656225EF26EC13793A92E344054773D63EA4A19DBB1D57295B";
        internal const string Release0518 = "3C3EF5C3FA35842B5020058B4432CE1DA0C11FBB8238EB85FC53F3C71365E3F7";
        // The last that left the pieces Nanite draws of a weapon as far apart as the scene.
        // 0.6.12 and 0.6.13: the last that let go of the relief where every contour runs one way.
        internal const string Release0612 = "B47829F71FD97E6242A79ACC9266C6645C1ECEA95E6FAB368929CFCEA82355B5";
        // The last that left a game in a full screen it went to by itself.
        internal const string Release0611 = "C3126F53634D7331B3F3A41FEF8CEF3D0FA2C15FE9B3611A077DF3E6824AE70A";
        internal const string Release0610 = "A6F054BAC74A3E84981B684DDC9DF6DE3A2DEF2BFF5D3F48AB46EC47BFB74742";
        internal const string Release069 = "6BE87C672440BF22A10075B13BD63E7D5A28DC9B736BB508808E00A271E808BA";
        internal const string Release068 = "87E34FEE083ED2849C1AFB59BAD347B597DF281C76CD807EA531A7DC13EC197B";
        // 0.6.6 and 0.6.7 share the same capture add-on.
        internal const string Release066 = "F06BAA3B54EA9929C090A0DB4EC8D16A5B6A5CC993B1E42013B118F3E0ABBBC6";
        internal const string Release065 = "DC02D7ECB03DBCC247D78B9EB35B4D8C690FB5B059340B3F5362BFA850D59A6A";
        internal const string Release064 = "20E17595DA2280172B270B8423E82EDD3575EE124AC72BA2703F86D135306F65";
        internal const string Release063 = "C4AF3142698F6936687039ADE43CCAEEAF0FCF36A1AB66D1DF9572BC740B6F88";
        internal const string Release062 = "BDB7E0369EB78835378059E486329713663EDE219DF8F573E0AAC0AD20B4019E";
        // 0.5.22 through 0.6.1: the last capture that let a game copy both its views to the left.
        internal const string Release060 = "6B17B44CB10279FBF9E2FAA7C34AD6143AE68ACD75C31DB38005636F753FEE90";
        // 0.5.20 and 0.5.21 share the same capture add-on.
        internal const string Release0520 = "03AE15420242672355F99B4BB4A9EDA3DA0C0808C097DC048A5FCF7D1BC837D6";
        internal const string Release0519 = "8EDD1E6FE1F5057505C93911634467A32937B70F1F588DA0EBE8CDA0D8E06BE2";
        // 0.5.8 through 0.5.15: the last capture that left a game's own two views as the game frames them.
        internal const string Release058 = "AA6DCB6913AB52B806A91E7ABEA44943740BFA1C69E2BD76CB185B517ED0BBFD";
        // 0.5.5 and 0.5.6 share the same capture add-on.
        internal const string Release055 = "0A4A837854690483050E02995AF9E3D82D1808629560AACB19ACF0180EFFA8DC";
        // 0.5.3 and 0.5.4 shipped the same sensor.
        internal const string Release054 = "F4D7139D5AE1E625F973612365F2EECFD8DA684D86F35131A65BE5CD14E96A95";
        internal const string Release052 = "CB4070116417C419C0AFA7450342CCFB41BECBD939FA278C6DA600EE195C33C0";
        internal const string Release051 = "AABA69DAF0F2A228FBDBD88969E2CEE6FE424F9D85A812595B595007D4C7B8C3";
        internal const string Release050 = "1FDB7B3F19F266A7E88A992EBA63B1938F08D0E5E20C2552085514E45B8348F1";
        internal const string Release040 = "12D8E328D0E95FB2FE013368E792543FC8ED8A7B7D1BAB78D69A12942FF866B8";
        internal const string Release030 = "4CF3F40B328F5C00643A1908BD424558B9CC26A6D98C233619EB8CB7BDF2D03F";
        internal const string LocalSmallPass = "C43FFF4D02F6714132E1422DE6436D9D30D0634D81F80A4703470B1F87D79801";
        internal const string LocalDepth = "630CADF35C198146E21D1CA97FF29F5D8DA983D62D4B060AEBC6D81155C441A7";
        internal const string BeforeModes = "0CEF24177F72A67FB34D81C3494DEF75850A84AEAEB832A84BD0AB1809F8052F";
        internal const string BeforeQueueReport = "05F7475235113BA9205D7B37FB1F6F6D5878167A9DB312F85C6274EFE7886E22";
        internal const string BeforeCrossQueue = "ABB586E23B75D24D424EE5CD5DF2149BF8BB39177546A5A24823A91198645C89";
        internal const string BeforeQueueAlias = "9A2F335E244D297BEEC49CFB6EA0A1E82BC2445C827A182B27F9A690EAC8F3D0";
        internal const string BeforeQueueStamp = "A45773D534DAAB5D67614737E64D63BE5733F4859E9F273DFFC29CA4B6C6DCA5";
        internal const string BeforeContinuity = "BF166CF1B0C1878A1327053E36212D149AA14ACD18D1193C55DC7D73FF0532B7";
        internal const string Preview2 = "DCC2DBA883BB3EFE2D9B870D71813852709C32B234185D81FBA21FB0296618A9";
        internal const string LocalPreview2 = "64240667C04E593E8AB03B7032A1DC51AADD38B11846BA3DFA6A61A778C2377C";
        internal const string Preview3 = "02DCD80FE66C71BB6DEFA9427FB888625444980EE43F1188C0D3EC23993E5657";
        internal const string LocalPreview3 = "1B7B03441F62EF3259BE8B5883DF5F504B3B835F41AC159042FAAFB00FB65AAD";
        internal const string Preview7 = "9F9F411FBF62A8E948D91E3F84D0E44A1135C15F8462B64B1B3847AD4902D66C";
        internal const string LocalPreview7 = "A5E7753AAF7AF10A8E5F10018DDDC0C6DB112F7FC6A71F55A93C15C6D68B3021";
        internal const string Preview41 = "F00459D1F27633769FC05BB1D08B9D42C7DA925017E178F0DF8AA6ACDE50619E";
        internal const string Preview40 = "1C208A5CE25910AB15637D3E8F44FCB500D51AA5D97D5E11729C29F392A849A3"; // previews 39 and 40
        internal const string Preview38 = "F176A24CEC13BDED871A9AAB9DC72F72D8D1C5D04A168CCE59146673CC189586";
        internal const string Preview37 = "1C561A631E773040F9EDFCBEA79C10F47EB494CD4C9E66892A828DA41C8EFB33";
        internal const string Preview36 = "DEFF1AF1C4E0221C49B4B5176C9BF7C5BB51201511F6195811E3C8CD39D6F044";
        internal const string Preview35 = "790A09404B218B843339638FB9F2F8AB7CB683D0B58A3BDE4C1A85F51039DC0F";
        internal const string Preview34 = "2930BFA57E75F7EF58E7ABCC1397498EF32D88850FF3FDA201A5F2AB2E660A4D";
        internal const string Preview33 = "33CBC15CCEA1765721C5C73E84C05874AA690BAD89BCDD973B47DDAF579DD3DE";
        internal const string Preview32 = "7F5F58AF3FAF7334A26888BA532F28FFA6143C7954F2087B9A5B068D400343E0";
        internal const string Preview31 = "7C2D89ACF7740D589FA380B6152BEEAC303B74C95BB1602D99789EB19C966774";
        internal const string Preview30 = "2CED9EDA67C993E8B74BFC04B47E7E192636D3083D7161632AB546499426AF7D";
        internal const string Preview29 = "53B21E4EFDD3B5F4AE5EF6A4E7ED0ABE917A968F999E8207167EB0E7747C3983";
        internal const string Preview28 = "D14855A325EA2F90C2D5A4EEFA70B56A6B3503044AA743EA9E6D4CF0D0A29529"; // previews 27 and 28
        internal const string Preview26 = "98FD60C3AC997402A4E58FEF469F6BD790066D3AC6E172C650928FFC75F4871C"; // previews 25 and 26
        internal const string Preview24 = "E854C01075A3C1E5C96C72BF064323F59A53940C272D56BF6190547570097391";
        internal const string Preview23 = "552F40D3B323201C953C3BE94F30404B0AD6212749A3F4B811245104900CB98E";
        internal const string Preview22 = "778D53308D23F574966D046C421465DB9E72BA8834D83CF2B54A7EC43A99BD51";
        internal const string Preview21 = "A5A222CBBC64146F2902E64B7D95C1B542BAA6C13682E8BB1C7FCF9FECC45FCF";
        internal const string Preview20 = "8965293BF7BBE29C03760C2328B9BEE535FC171B59A9161380929955D986C70A";
        internal const string Preview19 = "CBC9A5DF73E4BECC7D02B41195687F1142250B7C1B0E0E8CAFEC898F5332072A";
        internal const string Preview18 = "B262052C388D1FE54A458DD56E081A9C586C6EF5CC79600FD2B1B24217E48524";
        internal const string Preview17 = "C2A1ADBCF6AD1112339D759A227112E104DDE8CA3FB708D9FF93DDAB904492CB";
        internal const string Preview16 = "B62035F8509263C2254304870BAE00DF1180DC2C42E2CFE2ACBD9338B61DF145";
        internal const string Preview15 = "E312000C33A0696F97374E6AF8738B2501AC5C9F91A1931B3EFDC1072A629238";
        internal const string Preview14 = "9A81C02C83777EED420D2F99E6EE440F07055B292FC9F1F8C5E129F758E3B89E";
        internal const string LocalPreview14 = "63478540A62A821D902386874371B810B85E4CBBA4E9ED26C3444E68400332B9";
        internal const string Preview13 = "C5FC12CD9FB7D8EA7DA6266ED68480B908AF580B85DBAD286427ACF48E4E408B";
        internal const string LocalPreview13 = "F7021C52F17A3DADDE815C1D6266491483409D1BDB1C29745765AA50518DFF71";
        internal const string Preview12 = "43ACCC0BE1996175A1787CC4F5C01BD2D09E653D80D904D566E52E9172C6041E";
        internal const string LocalPreview12 = "23014D783DC11DC759E16E3788B048E9A51243B5B4549BB028BF3BE22E5AC75C";
        internal const string Preview11 = "AE9C9DB190469264BA8F5A0908671B1455F23FA1A625B24A54D4459623EA43B5";
        internal const string LocalPreview11 = "15CD66D8083ABE93B6D0470CF88799FE66E430796E3B30FD181F6F8A6018237A";
        internal const string Preview10 = "98E0C056F99F34E20B69907E4AB7737D643F1A33ED5A5171F9CD901A69A740FD";
        internal const string LocalPreview10 = "EE72BA4A1E32AEE33D9E939A1F9E9DBA214FE3DED92551BCA2C2E9644F630F93";
        internal const string Preview9 = "B892F003351DB63BC24BC7A19EAE8318839ECCB86C2B23151FB8577C66409D24";
        internal const string LocalPreview9 = "DDEEF5018E83C20419514383A1471A405A4DEE0849BA7B4073FC82AB27E40DFD";
        internal const string Preview8 = "C53F04A6957C9AA4694F9507C5F7845F3E33B1A5B72FAD427C14B77999DE8B1C";
        internal const string LocalPreview8 = "4DCFDD7F822F4D34D224D0F5024EC2AA86F998511C1F3A50909AF13C4AC5EF15";
        // Previews 5 and 6 shipped the same sensor.
        internal const string Preview6 = "376D92C5278841CBA84EB5A4261A70DA8AA846048C855E80CD73EC3F70171C8B";
        internal const string LocalPreview6 = "376DE5041E1FB66CB08D298358ECDE67D84D98288ACF855C8A319649C9AE2E3E";
        internal const string Preview4 = "D803E1152E64CA926E6EC46A05072FBCB4D54CCDEE7376AC5F61180B76A92C4C";
        internal const string LocalPreview4 = "DC93296EA2319E9E6B07C012D18AE406A7D891BA6BDD2004342F196DE61FB9E9";
        internal const string Release020 = "191B4C6A650108C1D25BDF14679DE6ADF624468D9F551787B8F277A256BAE3E8";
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

        static string RuntimeHash(CaptureMode mode) { return mode==CaptureMode.Standard?Full:Full691; }
        static string RuntimePath(CaptureMode mode) { return mode==CaptureMode.Standard?AppFiles.ReShade:AppFiles.ReShade691; }
        // What a mode has, or had in an earlier SyPlay3D.
        static bool RuntimeOf(CaptureMode mode,string hash) { return hash==RuntimeHash(mode) || (mode!=CaptureMode.Standard && hash==Full69); }
        static bool SupportsModes(string hash) {
            return hash!=null && (hash==PluginHash || hash==Release0612 || hash==Release0611 || hash==Release0610 || hash==Release069 || hash==Release068 || hash==Release066 || hash==Release065 || hash==Release064 || hash==Release063 || hash==Release062 || hash==Release060 || hash==Release0520 || hash==Release0519 || hash==Release0518 || hash==Release0517 || hash==Release0516 || hash==Release058 || hash==Release057 || hash==Release055 || hash==Release054 || hash==Release052 || hash==Release051 || hash==Release050 ||
                hash==Release040 || hash==Release030 || hash==LocalSmallPass || hash==LocalDepth ||
                hash==BeforeQueueReport ||
                hash==BeforeCrossQueue || hash==BeforeQueueAlias || hash==BeforeQueueStamp ||
                hash==BeforeContinuity || hash==BeforeIndirect || hash==BeforeRename || hash==Release020 ||
                hash==Preview2 || hash==LocalPreview2 ||
                hash==Preview3 || hash==LocalPreview3 ||
                hash==Preview4 || hash==LocalPreview4 ||
                hash==Preview6 || hash==LocalPreview6 ||
                hash==Preview7 || hash==LocalPreview7 ||
                hash==Preview8 || hash==LocalPreview8 ||
                hash==Preview9 || hash==LocalPreview9 ||
                hash==Preview10 || hash==LocalPreview10 ||
                hash==Preview41 || hash==Preview40 || hash==Preview38 || hash==Preview37 || hash==Preview36 || hash==Preview35 || hash==Preview34 || hash==Preview33 || hash==Preview32 || hash==Preview31 || hash==Preview30 || hash==Preview29 || hash==Preview28 || hash==Preview26 || hash==Preview24 || hash==Preview23 || hash==Preview22 || hash==Preview21 || hash==Preview20 || hash==Preview19 || hash==Preview18 || hash==Preview17 || hash==Preview16 || hash==Preview15 ||
                hash==Preview14 || hash==LocalPreview14 ||
                hash==Preview13 || hash==LocalPreview13 ||
                hash==Preview12 || hash==LocalPreview12 ||
                hash==Preview11 || hash==LocalPreview11);
        }
        static bool Current(string hash) {
            return hash==BeforeModes || SupportsModes(hash);
        }
        // One of ours, recognised, and not the one shipped here.
        internal static bool Behind(string hash) { return hash!=PluginHash && Current(hash); }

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
        // `runtime`: the ReShade added with it; null when it was there before.
        static string Proof(string hash,string runtime,bool ini,CaptureMode mode=CaptureMode.Standard) {
            string header=mode==CaptureMode.CaptureOnly?CaptureHeader:"SyPlay 3D v2";
            return header+"\n"+hash+"\n"+(runtime??"-")+"\n"+(ini?IniHash:"-");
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
            // Outdated: the capture is not the one shipped here, which a game's own two eyes need.
            // DiagnosticUpdate: and it would be better for depth too.
            public bool DiagnosticUpdate, Outdated;
            // The ReShade added with it, and whether this SyPlay3D ships a later one for its mode.
            public string RuntimeHash;
            public bool RuntimeOutdated;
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
                files.RuntimeHash=Full;
            } else if(proof.StartsWith("SyPlay 3D v1 ",StringComparison.Ordinal)) {
                hash=proof.Substring("SyPlay 3D v1 ".Length);
                if(!Known(hash)) return null;
                ini=false;
            } else {
                string[] fields=proof.Split('\n');
                if(fields.Length!=4 || !Regex.IsMatch(fields[1],@"\A[A-F0-9]{64}\z")) return null;
                hash=fields[1];
                if(fields[2]==Full69 || fields[2]==Full691)
                    mode=fields[0]==CaptureHeader?CaptureMode.CaptureOnly:CaptureMode.Compatibility;
                files.RuntimeAdded=RuntimeOf(mode,fields[2]);
                files.RuntimeHash=files.RuntimeAdded?fields[2]:null;
                ini=fields[3]==IniHash;
                if((ini && !files.RuntimeAdded) || proof!=Proof(hash,files.RuntimeHash,ini,mode)) return null;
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
                if(Hash(at(runtime))!=files.RuntimeHash) return null;
                files.Files[runtime]=files.RuntimeHash;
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
            files.RuntimeOutdated=files.Mode.HasValue && !old && !runtimeOff && !captureOff && files.RuntimeHash!=RuntimeHash(mode);
            files.CanPause=files.Mode.HasValue && !old && Current(hash) && !runtimeOff && !captureOff;
            files.Outdated=!old && !runtimeOff && !captureOff && Behind(hash) && files.Files.ContainsKey(Name) &&
                (proof.StartsWith("SyPlay 3D v2\n",StringComparison.Ordinal) ||
                 proof.StartsWith(CaptureHeader+"\n",StringComparison.Ordinal));
            files.DiagnosticUpdate=files.Outdated && Better(hash);
            return files;
        }
        // These builds already have queue diagnostics. Preserve the local depth fixes.
        static bool Better(string hash) { return hash!=Release030 && hash!=LocalSmallPass && hash!=LocalDepth; }

        // The capture is in the game's folder and not paused, for the covers: its receipt is read, nothing is verified.
        // `behind`: by its word, the one shipped here is a later one.
        internal static bool Beside(string game,out bool behind) {
            behind=false;
            if(String.IsNullOrEmpty(game)) return false;
            string dir=Path.GetDirectoryName(game);
            if(File.Exists(Path.Combine(dir,InactiveRuntime))) return false;
            if(!File.Exists(Path.Combine(dir,Name))) return File.Exists(Path.Combine(dir,OldName));
            try {
                var receipt=new FileInfo(Path.Combine(dir,Receipt));
                if(receipt.Exists && receipt.Length<=4096) {
                    string[] said=File.ReadAllText(receipt.FullName).Split('\n');
                    behind=said.Length==4 && (Upgradable(said[1]) || (Behind(said[1]) && Better(said[1])));
                }
            } catch(IOException) {} catch(UnauthorizedAccessException) {}
            return true;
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
            if(runtime && runtimeHash!=Full && runtimeHash!=Full69 && runtimeHash!=Full691) { issue=Runtime; return Check.Conflict; }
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
            if(confirmed==null || !(confirmed.Outdated || confirmed.RuntimeOutdated) || !Games.StillEligible(game) ||
               Inspect(game.Exe)!=Check.Installed) throw new InvalidOperationException();
            // A later ReShade goes in as a change of mode does, with the capture and the receipt.
            if(confirmed.RuntimeOutdated)
                Deploy(game.Exe,true,confirmed.Files.ContainsKey(Config),confirmed.Mode.Value,Check.Installed,confirmed);
            else Update(game.Exe,confirmed);
        }
        // Upgrade only the identified capture pair. Keep the original ownership
        // of ReShade and its INI, including any edits made since installation.
        static void Update(string exe,Ownership confirmed=null) {
            string dir=Path.GetDirectoryName(exe), plugin=Path.Combine(dir,Name), receipt=Path.Combine(dir,Receipt);
            var owned=Owned(dir);
            if(owned==null || !owned.Files.ContainsKey(Name) || !owned.Files.ContainsKey(Receipt))
                throw new InvalidOperationException();
            if(confirmed==null ? !Upgradable(owned.Files[Name]) :
                !owned.Outdated || owned.Files.Count!=confirmed.Files.Count ||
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
            var receipt=Encoding.ASCII.GetBytes(Proof(PluginHash,runtime?RuntimeHash(mode):null,ini,mode));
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
