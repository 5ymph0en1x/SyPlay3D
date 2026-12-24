using System;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using IO=System.IO;

namespace SyPlay {
    // Conforming: the line is there. Missing: it can be added. Unsafe: a link on the way, or not a file of settings.
    internal enum IniState { Conforming, Missing, Unsafe }
    internal enum IniReturn { Nothing, Returned, Changed }

    // What is remembered of the lines added to one file.
    public sealed class IniRecord {
        public string Word { get; set; }        // the player's: "yes", "no", null: not asked
        public string Project { get; set; }     // <local>\<this>\Saved\Config\Windows\<file> was written
        public string Written { get; set; }     // SHA-256 of what was written there. Null: nothing to give back
        public string Original { get; set; }    // SHA-256 of what was there, null: there was none
        public string Kept { get; set; }        // the original's name now, beside it
        public string Lines { get; set; }       // GameIni.Name of what it was written for. Null: before 0.6.6, one line a file
    }

    // One of the player's files of settings of an Unreal Engine game, and the line it needs, or some of one section.
    // Written only after a yes, by the launcher; the original is kept beside it and given back with the 3D.
    internal sealed class GameIni {
        // Lets the game's window be larger than the screen.
        internal static readonly GameIni Window=new GameIni("Game.ini","[/Script/EngineSettings.GeneralProjectSettings]",
            "bUseBorderlessWindow","True",value=>value=="1" || Games.Same(value,"True") || Games.Same(value,"Yes") || Games.Same(value,"On"));
        // Turns off the depth of field, which Unreal can get wrong in the second view of -emulatestereo: values below
        // zero there, that its bloom spreads as neon colours (Valor Mortis; Epic's forum has it for 5.5.4).
        internal static readonly GameIni Blur=new GameIni("Engine.ini","[SystemSettings]","r.DepthOfFieldQuality","0",
            value=>{ int quality; return Int32.TryParse(value,out quality) && quality<=0; });
        // Turns off Lumen's reflections, wrong in that second view too: sparks of colour on metal and wet ground
        // (S.T.A.L.K.E.R. 2; Epic's forum has it for 5.5.4, UE-220474).
        internal static readonly GameIni Reflections=new GameIni("Engine.ini","[SystemSettings]","r.Lumen.Reflections.Allow","0",
            value=>{ int allow; return Int32.TryParse(value,out allow) && allow==0; });
        // Turns off the smoothing of what is seen through water and glass. Unreal does it for the first view alone, and
        // hands the result to both: where the right eye looks through, old pictures pile up. Read in the program of
        // S.T.A.L.K.E.R. 2, Unreal 5.5; the two eyes then take the picture itself, and only blurred glass may flicker.
        internal static readonly GameIni Refractions=new GameIni("Engine.ini","[SystemSettings]","r.Refraction.Blur.TemporalAA","0",
            value=>{ int smooth; return Int32.TryParse(value,out smooth) && smooth<=0; });
        // The games known to need these two, by project: the others are not asked.
        static readonly string[] Sparks={"Stalker2"}, Trails={"Stalker2"};
        internal static bool Sparkles(string exe) { return Sparks.Any(project=>Games.Same(project,Project(exe))); }
        internal static bool Smears(string exe) { return Trails.Any(project=>Games.Same(project,Project(exe))); }

        internal readonly string File, Section, Name, Line;
        readonly Func<string,bool> does;
        readonly GameIni[] lines;       // itself, or those it is made of
        GameIni(string file,string section,string name,string value,Func<string,bool> does) {
            File=file; Section=section; Name=name; Line=name+"="+value;
            this.does=does;
            lines=new[]{this};
        }
        GameIni(GameIni[] together) {
            File=together[0].File; Section=together[0].Section; lines=together;
            Name=String.Join(" ",together.Select(l=>l.Name)); Line=String.Join("\n",together.Select(l=>l.Line));
        }
        // Lines of one file and one section, as one.
        internal static GameIni Together(params GameIni[] some) {
            if(some.Any(l=>l.File!=some[0].File || l.Section!=some[0].Section)) throw new InvalidOperationException();
            return some.Length==1 ? some[0] : new GameIni(some);
        }
        string Kept { get { return File+".before-SyPlay3D"; } }
        const int Largest=1024*1024;
        // The checks put a folder of their own, before anything else.
        internal static string Local=Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);

        // As unreal_game_ini (src/core/unreal_stereo.cpp), so that the engine reads the same file:
        // <game>\<Project>\Binaries\Win64\<program>. Null when the program is not laid out so.
        internal string Locate(string exe) { return String.IsNullOrEmpty(Local) ? null : InProject(Project(exe)); }
        static string Project(string exe) {
            if(String.IsNullOrEmpty(exe)) return null;
            string binaries=Path.GetDirectoryName(Path.GetDirectoryName(exe)??"");
            if(String.IsNullOrEmpty(binaries) || !Games.Same(Path.GetFileName(binaries),"Binaries")) return null;
            return Path.GetFileName(Path.GetDirectoryName(binaries));
        }
        string InProject(string project) {
            if(String.IsNullOrEmpty(project) || project=="." || project==".." || project.IndexOfAny(Path.GetInvalidFileNameChars())>=0) return null;
            return Path.Combine(Local,project,"Saved","Config","Windows",File);
        }
        // Every folder down to the file, those that exist: nothing is written through a link.
        static bool Plain(string path) {
            for(string at=path; !String.IsNullOrEmpty(at); at=Path.GetDirectoryName(at)) {
                try { if((IO.File.GetAttributes(at)&FileAttributes.ReparsePoint)!=0) return false; }
                catch(FileNotFoundException) {} catch(DirectoryNotFoundException) {}
            }
            return true;
        }
        // S.T.A.L.K.E.R. 2's own option, on: its shadows and its weapon are worked out beside the drawing, once for
        // both eyes. The right one loses the light of the sun or the moon, and the weapon cannot be brought together.
        // Read only: the game writes that file again each time it closes, and its menu is the place to change it.
        internal static bool AsyncCompute(string exe) {
            if(String.IsNullOrEmpty(Local) || !Sparkles(exe)) return false;
            string path=Path.Combine(Local,Project(exe),"Saved","GameSettings","AppliedSettingsWin64.cfg");
            try {
                var file=new FileInfo(path);
                if(!file.Exists || file.Length>Largest || !Plain(path)) return false;
                bool on=false;
                foreach(string line in IO.File.ReadAllLines(path)) {
                    var said=line.Split(new[]{'='},2);
                    if(said.Length==2 && Games.Same(said[0].Trim(),"AsyncCompute")) on=Games.Same(said[1].Trim(),"true");
                }
                return on;
            } catch(IOException) {} catch(UnauthorizedAccessException) {}
            return false;
        }
        static string Digest(byte[] bytes) {
            using(var sha=SHA256.Create()) return BitConverter.ToString(sha.ComputeHash(bytes)).Replace("-","");
        }

        // The file as characters, one for each unit of its encoding, so that every byte of it can be kept: Unreal
        // writes plain text, or UTF-16 when it needs to. Null: not a text.
        sealed class Text {
            public string All;
            public int Mark, Wide=1;    // bytes before the first character, and of each
            public bool High;           // the high byte comes first
            public static Text Of(byte[] b) {
                var t=new Text();
                if(b.Length>=2 && ((b[0]==0xFF && b[1]==0xFE) || (b[0]==0xFE && b[1]==0xFF))) {
                    t.Mark=t.Wide=2;
                    t.High=b[0]==0xFE;
                } else if(b.Length>=3 && b[0]==0xEF && b[1]==0xBB && b[2]==0xBF) t.Mark=3;
                if((b.Length-t.Mark)%t.Wide!=0) return null;
                var units=new char[(b.Length-t.Mark)/t.Wide];
                for(int i=0;i<units.Length;++i) {
                    int at=t.Mark+i*t.Wide;
                    units[i]=(char)(t.Wide==1 ? b[at] : t.High ? b[at]<<8|b[at+1] : b[at+1]<<8|b[at]);
                    if(units[i]=='\0') return null;
                }
                t.All=new string(units);
                return t;
            }
            // ASCII only is ever added.
            public byte[] Bytes(string ascii) {
                return Wide==1 ? Encoding.ASCII.GetBytes(ascii) : new UnicodeEncoding(High,false).GetBytes(ascii);
            }
        }
        // Read as Unreal does: sections of one name are one, and the last value stands. `end`: where a line can be
        // added to that section, after the last one that says something; -1 without such a section.
        // The lines that are not there, or do not stand.
        GameIni[] Missing(Text text,out int end) {
            bool inside=false;
            var on=new bool[lines.Length];
            end=-1;
            for(int start=0; start<text.All.Length;) {
                int stop=text.All.IndexOf('\n',start);
                if(stop<0) stop=text.All.Length;
                string line=text.All.Substring(start,stop-start).Trim();
                if(line.StartsWith("[",StringComparison.Ordinal)) inside=Games.Same(line,Section);
                else if(inside && !line.StartsWith(";",StringComparison.Ordinal)) {
                    int equal=line.IndexOf('=');
                    for(int i=0;equal>=0 && i<lines.Length;++i)
                        if(Games.Same(line.Substring(0,equal).Trim(),lines[i].Name)) on[i]=lines[i].does(line.Substring(equal+1).Trim());
                }
                if(inside && line!="") {
                    end=stop;
                    while(end>start && (text.All[end-1]=='\r' || text.All[end-1]==' ' || text.All[end-1]=='\t')) --end;
                }
                start=stop+1;
            }
            return lines.Where((line,i)=>!on[i]).ToArray();
        }
        internal bool Conforms(byte[] bytes) {
            var text=Text.Of(bytes);
            int end;
            return text!=null && Missing(text,out end).Length==0;
        }
        // The same file and what it lacks, with its section when there is none. Null: not a text to add it to.
        internal byte[] With(byte[] was) {
            var text=Text.Of(was);
            if(text==null) return null;
            int end;
            var missing=Missing(text,out end);
            if(missing.Length==0) return was;
            int lf=text.All.IndexOf('\n');
            string nl=lf>0 && text.All[lf-1]=='\r' || lf<0 ? "\r\n" : "\n";
            string lack=String.Join(nl,missing.Select(l=>l.Line)), added=nl+lack;
            if(end<0) {
                end=text.All.Length;
                added=(end==0?"":text.All.EndsWith("\n",StringComparison.Ordinal)?nl:nl+nl)+Section+nl+lack+nl;
            }
            int at=text.Mark+end*text.Wide;
            return was.Take(at).Concat(text.Bytes(added)).Concat(was.Skip(at)).ToArray();
        }

        internal IniState State(string path) {
            try {
                if(!Plain(path) || Directory.Exists(path)) return IniState.Unsafe;
                var file=new FileInfo(path);
                if(!file.Exists) return IniState.Missing;
                if(file.Length>Largest) return IniState.Unsafe;
                var bytes=IO.File.ReadAllBytes(path);
                return Conforms(bytes) ? IniState.Conforming : With(bytes)!=null ? IniState.Missing : IniState.Unsafe;
            } catch(IOException) {} catch(UnauthorizedAccessException) {}
            return IniState.Unsafe;
        }

        static void Lock(string path,bool locked) {
            var now=IO.File.GetAttributes(path);
            IO.File.SetAttributes(path,locked ? now|FileAttributes.ReadOnly : now&~FileAttributes.ReadOnly);
        }
        static void Forget(IniRecord record) { record.Project=record.Written=record.Original=record.Kept=record.Lines=null; }

        // Adds the line, after the player's yes. The original is not rewritten: it is renamed, with its date and its
        // read-only state. `noted`: the record says what is about to be done, and must reach the disk first.
        internal void Write(IniRecord record,string path,Action noted) {
            if(State(path)!=IniState.Missing) throw new InvalidOperationException();
            string dir=Path.GetDirectoryName(path);
            Directory.CreateDirectory(dir);
            byte[] was=IO.File.Exists(path) ? IO.File.ReadAllBytes(path) : null;
            byte[] now=With(was??new byte[0]);
            if(now==null || !Conforms(now)) throw new InvalidDataException(path);
            string kept=null;
            if(was!=null) {
                // An original kept from another time is never written over.
                for(int i=1;kept==null && i<100;++i) {
                    string name=i==1 ? Kept : Kept+"."+i;
                    if(!IO.File.Exists(Path.Combine(dir,name)) && !Directory.Exists(Path.Combine(dir,name))) kept=name;
                }
                if(kept==null) throw new IOException(Kept);
            }
            record.Word="yes";
            record.Project=Path.GetFileName(Path.GetDirectoryName(Path.GetDirectoryName(Path.GetDirectoryName(dir))));
            record.Written=Digest(now);
            record.Original=was==null ? null : Digest(was);
            record.Kept=kept;
            record.Lines=Name;
            string temp=path+"."+Guid.NewGuid().ToString("N")+".tmp";
            bool moved=false, done=false;
            try {
                noted();
                using(var file=new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None)) {
                    file.Write(now,0,now.Length);
                    file.Flush(true);
                }
                if(was!=null) {
                    if(Digest(IO.File.ReadAllBytes(path))!=record.Original) throw new IOException(path);
                    IO.File.Move(path,Path.Combine(dir,kept));
                    moved=true;
                }
                IO.File.Move(temp,path);
                done=true;
                Lock(path,true);
            } finally {
                if(!done) {
                    if(moved && !IO.File.Exists(path)) IO.File.Move(Path.Combine(dir,kept),path);
                    if(IO.File.Exists(temp)) IO.File.Delete(temp);
                    Forget(record);
                }
            }
        }

        // What stands there is what was written, and what was there before it can be given back.
        internal bool Ours(IniRecord record) {
            if(record.Written==null) return false;
            // The record is a file anyone can edit: it names a project and an original, never a path.
            string path=InProject(record.Project), dir=path==null ? null : Path.GetDirectoryName(path);
            string kept=record.Kept;
            return path!=null && Plain(path) && Is(path,record.Written) && (kept==null ? record.Original==null :
                kept.StartsWith(Kept,StringComparison.Ordinal) && Path.GetFileName(kept)==kept &&
                Plain(Path.Combine(dir,kept)) && Is(Path.Combine(dir,kept),record.Original));
        }
        // The original comes back, or no file where there was none, and only in place of what was written here. Changed
        // since, or without its original, the file stays as it is. Either way nothing is remembered of it afterwards.
        internal IniReturn GiveBack(IniRecord record) {
            if(record.Written==null) return IniReturn.Nothing;
            bool ours=Ours(record);
            if(ours) {
                string path=InProject(record.Project), dir=Path.GetDirectoryName(path), kept=record.Kept;
                string parked=path+"."+Guid.NewGuid().ToString("N")+".tmp";
                IO.File.Move(path,parked);
                try { if(kept!=null) IO.File.Move(Path.Combine(dir,kept),path); }
                catch { IO.File.Move(parked,path); throw; }
                Lock(parked,false);
                IO.File.Delete(parked);
            }
            Forget(record);
            record.Word=null;
            return ours ? IniReturn.Returned : IniReturn.Changed;
        }
        static bool Is(string path,string hash) {
            return IO.File.Exists(path) && new FileInfo(path).Length<=Largest+4096 && Digest(IO.File.ReadAllBytes(path))==hash;
        }
    }
}
