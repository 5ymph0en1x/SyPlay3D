using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace SyPlay {
    internal enum Picture { Cover, Hero, Logo }

    // A game's pictures: the player's own, then those Steam keeps on this PC, then a cover drawn from the icon of its
    // program. Steam's cache and the games' folders are only read. Everything given back is frozen: any thread may ask.
    internal static class Artwork {
        // The checks put folders and answers of their own here.
        internal static string Own=Path.Combine(AppFiles.Data,"Covers");
        internal static Func<IEnumerable<string>> Caches=()=>Games.SteamRoots().Select(root=>Path.Combine(root,@"appcache\librarycache"));
        internal static Func<string,byte[]> Web=Fetch;

        const int Most=12*1024*1024;
        static readonly Dictionary<Picture,string[]> Names=new Dictionary<Picture,string[]>{
            {Picture.Cover,new[]{"library_600x900_2x.jpg","library_600x900.jpg","library_capsule_2x.jpg","library_capsule.jpg"}},
            {Picture.Hero,new[]{"library_hero.jpg"}},
            {Picture.Logo,new[]{"logo.png"}}};

        static string Kind(Picture picture) { return picture==Picture.Cover ? "cover" : picture==Picture.Hero ? "hero" : "logo"; }
        // A key is a Steam number or "local-" and 32 letters (Games.LocalKey): nothing else names a file.
        static bool Named(string key) { return key!=null && Regex.IsMatch(key,@"\A(?:[1-9]\d{0,9}|local-[0-9A-F]{32})\z"); }

        internal static T Quiet<T>(Func<T> read,T none) {
            try { return read(); }
            catch(IOException) {} catch(UnauthorizedAccessException) {} catch(System.Security.SecurityException) {}
            catch(ArgumentException) {} catch(NotSupportedException) {} catch(InvalidOperationException) {}   // and WebException
            catch(FormatException) {} catch(OverflowException) {} catch(COMException) {}
            return none;
        }

        // ---------------------------------------------------------------- on this PC

        static string OwnFile(string key,Picture picture) {
            if(!Named(key)) return null;
            return new[]{".jpg",".png"}.Select(ext=>Path.Combine(Own,key+"."+Kind(picture)+ext)).FirstOrDefault(File.Exists);
        }
        internal static bool HasOwn(Game game) { return OwnFile(game.Key,Picture.Cover)!=null; }

        // Steam's number: its own for a Steam game, else the one the game's folder says.
        internal static string Number(Game game) {
            if(!game.Standalone) return game.SteamId;
            foreach(string dir in new[]{Path.GetDirectoryName(game.Exe??""),game.Root}.Where(d=>!String.IsNullOrEmpty(d))) {
                string number=Quiet(()=>{
                    var file=new FileInfo(Path.Combine(dir,"steam_appid.txt"));
                    return file.Exists && file.Length<=64 ? File.ReadAllText(file.FullName).Trim(' ','\r','\n','\t','\0') : null;
                },null);
                // 480 is the example of Steam's own kit: it says nothing of the game.
                if(number!=null && number!="480" && Regex.IsMatch(number,@"\A[1-9]\d{0,9}\z")) return number;
            }
            return null;
        }

        // Steam files a picture beside the others of its game, or in a folder named after its contents.
        static string Cached(string number,Picture picture) {
            if(number==null || !Regex.IsMatch(number,@"\A[1-9]\d{0,9}\z")) return null;
            foreach(string cache in Quiet(()=>Caches().ToList(),new List<string>())) {
                string found=Quiet(()=>{
                    string home=Path.Combine(cache,number);
                    var folders=Directory.Exists(home) ? new[]{home}.Concat(Directory.GetDirectories(home)).ToList() : new List<string>();
                    foreach(string name in Names[picture]) {
                        string path=folders.Select(folder=>Path.Combine(folder,name)).Where(File.Exists)
                            .OrderByDescending(File.GetLastWriteTimeUtc).FirstOrDefault();
                        if(path!=null) return path;
                        // The older cache: one folder, the number in front of the name.
                        path=Path.Combine(cache,number+"_"+name);
                        if(File.Exists(path)) return path;
                    }
                    return null;
                },null);
                if(found!=null) return found;
            }
            return null;
        }

        internal static string Find(Game game,Picture picture) {
            string own=OwnFile(game.Key,picture);
            return own ?? Cached(Number(game),picture);
        }

        // Read whole and closed: the file is never held. `width`: what the screen needs, 0 for its own size.
        internal static BitmapSource Read(byte[] bytes,int width) {
            return Quiet<BitmapSource>(()=>{
                using(var stream=new MemoryStream(bytes)) {
                    var size=BitmapDecoder.Create(stream,BitmapCreateOptions.DelayCreation|BitmapCreateOptions.IgnoreColorProfile,BitmapCacheOption.None).Frames[0];
                    if(size.PixelWidth<2 || size.PixelHeight<2 || size.PixelWidth>16384 || size.PixelHeight>16384) return null;
                    stream.Position=0;
                    var image=new BitmapImage();
                    image.BeginInit();
                    image.CacheOption=BitmapCacheOption.OnLoad;
                    image.CreateOptions=BitmapCreateOptions.IgnoreColorProfile;
                    if(width>0 && size.PixelWidth>width) image.DecodePixelWidth=width;
                    image.StreamSource=stream;
                    image.EndInit();
                    image.Freeze();
                    return image;
                }
            },null);
        }
        static byte[] Bytes(string path) {
            using(var file=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete)) {
                if(file.Length>Most*2) return new byte[0];
                var bytes=new byte[file.Length];
                int at=0,read;
                while(at<bytes.Length && (read=file.Read(bytes,at,bytes.Length-at))>0) at+=read;
                return bytes;
            }
        }
        internal static BitmapSource Load(Game game,Picture picture,int width) {
            string path=Find(game,picture);
            return path==null ? null : Read(Quiet(()=>Bytes(path),new byte[0]),width);
        }

        // ---------------------------------------------------------------- the player's own

        // A copy, at the size a cover is shown: the picture chosen can be moved or deleted afterwards.
        internal static bool Choose(Game game,string path) {
            var picture=Read(Quiet(()=>Bytes(path),new byte[0]),0);
            if(picture==null || !Named(game.Key)) return false;
            double scale=Math.Min(1,900.0/picture.PixelHeight);
            BitmapSource fitted=scale<1 ? new TransformedBitmap(picture,new ScaleTransform(scale,scale)) : picture;
            var encoder=new JpegBitmapEncoder{QualityLevel=92};
            encoder.Frames.Add(BitmapFrame.Create(fitted));
            using(var stream=new MemoryStream()) {
                encoder.Save(stream);
                return Keep(game.Key,Picture.Cover,".jpg",stream.ToArray());
            }
        }
        static bool Keep(string key,Picture picture,string ext,byte[] bytes) {
            if(!Named(key)) return false;
            return Quiet(()=>{
                Directory.CreateDirectory(Own);
                string path=Path.Combine(Own,key+"."+Kind(picture)+ext),temp=path+"."+Guid.NewGuid().ToString("N")+".tmp";
                try {
                    File.WriteAllBytes(temp,bytes);
                    foreach(string other in new[]{".jpg",".png"}) File.Delete(Path.Combine(Own,key+"."+Kind(picture)+other));
                    File.Move(temp,path);
                } finally { File.Delete(temp); }
                return true;
            },false);
        }
        // Back to Steam's own picture, or to the drawn one. Only files of this folder, named after this game.
        internal static bool Forget(Game game) {
            if(!Named(game.Key)) return false;
            return Quiet(()=>{
                foreach(Picture picture in new[]{Picture.Cover,Picture.Hero,Picture.Logo})
                    foreach(string ext in new[]{".jpg",".png"}) {
                        string path=Path.Combine(Own,game.Key+"."+Kind(picture)+ext);
                        if(File.Exists(path)) File.Delete(path);
                    }
                return true;
            },false);
        }

        // ---------------------------------------------------------------- the drawn cover

        [DllImport("user32.dll",CharSet=CharSet.Unicode)]
        static extern uint PrivateExtractIcons(string file,int index,int width,int height,IntPtr[] icons,uint[] ids,uint count,uint flags);
        [DllImport("user32.dll")]
        static extern bool DestroyIcon(IntPtr icon);

        internal static BitmapSource Icon(string exe) {
            return Quiet<BitmapSource>(()=>{
                if(String.IsNullOrEmpty(exe) || exe.Length>=260 || !File.Exists(exe)) return null;
                var icons=new IntPtr[1];
                uint found=PrivateExtractIcons(exe,0,256,256,icons,new uint[1],1,0);
                if(found==0 || found==UInt32.MaxValue || icons[0]==IntPtr.Zero) return null;
                try {
                    // A copy of the pixels: the icon itself is given back to Windows.
                    var image=new WriteableBitmap(new FormatConvertedBitmap(
                        Imaging.CreateBitmapSourceFromHIcon(icons[0],Int32Rect.Empty,BitmapSizeOptions.FromEmptyOptions()),PixelFormats.Bgra32,null,0));
                    image.Freeze();
                    return image;
                } finally { DestroyIcon(icons[0]); }
            },null);
        }

        // Seen on the dark side of the window: what is drawn is light enough on the whole.
        internal static bool Bright(BitmapSource logo) {
            if(logo==null) return false;
            var pixels=new FormatConvertedBitmap(logo,PixelFormats.Bgra32,null,0);
            int stride=pixels.PixelWidth*4;
            var data=new byte[stride*pixels.PixelHeight];
            pixels.CopyPixels(data,stride,0);
            double light=0,all=0;
            for(int i=0;i<data.Length;i+=4) {
                double alpha=data[i+3]/255.0;
                all+=alpha;
                light+=alpha*(.0722*data[i]+.7152*data[i+1]+.2126*data[i+2])/255;
            }
            return all>0 && light/all>=.25;
        }

        static readonly Color Night=Color.FromRgb(0x27,0x39,0x53);
        // The colour an icon is remembered by, dark enough for white letters. Greys have none: the launcher's own.
        internal static Color Shade(BitmapSource icon) {
            if(icon==null) return Night;
            var pixels=new FormatConvertedBitmap(icon,PixelFormats.Bgra32,null,0);
            int stride=pixels.PixelWidth*4;
            var data=new byte[stride*pixels.PixelHeight];
            pixels.CopyPixels(data,stride,0);
            var weight=new double[24];
            var hueX=new double[24]; var hueY=new double[24];
            double all=0;
            for(int i=0;i<data.Length;i+=4) {
                if(data[i+3]<128) continue;
                double b=data[i]/255.0,g=data[i+1]/255.0,r=data[i+2]/255.0,high=Math.Max(r,Math.Max(g,b)),low=Math.Min(r,Math.Min(g,b));
                ++all;
                if(high-low<.12 || high<.15) continue;
                double hue=high==r ? (g-b)/(high-low) : high==g ? 2+(b-r)/(high-low) : 4+(r-g)/(high-low);
                hue=(hue*60+360)%360;
                double amount=(high-low)*high;
                int bin=(int)(hue/15)%24;
                weight[bin]+=amount;
                hueX[bin]+=amount*Math.Cos(hue*Math.PI/180);
                hueY[bin]+=amount*Math.Sin(hue*Math.PI/180);
            }
            int best=Array.IndexOf(weight,weight.Max());
            if(all==0 || weight[best]<all*.02) return Night;
            return FromHue((Math.Atan2(hueY[best],hueX[best])*180/Math.PI+360)%360,.62,.34);
        }
        static Color FromHue(double hue,double saturation,double value) {
            Func<double,byte> part=n=>{
                double k=(n+hue/60)%6;
                return (byte)Math.Round(255*(value-value*saturation*Math.Max(0,Math.Min(Math.Min(k,4-k),1))));
            };
            return Color.FromRgb(part(5),part(3),part(1));
        }

        // ---------------------------------------------------------------- Steam's store, only when the player asks

        // The same title but for its punctuation, its accents and its marks.
        internal static string Plain(string title) {
            var text=new StringBuilder();
            foreach(char c in (title??"").Replace("&"," and ").Normalize(NormalizationForm.FormKD).ToLowerInvariant())
                if(Char.IsLetterOrDigit(c) && c<0x250 && c!='\u00AA' && c!='\u00BA') text.Append(c);
            // "TM" written as one sign becomes two letters above.
            return text.ToString();
        }
        static string Unmarked(string name) { return Regex.Replace(name??"","[\u2122\u00AE\u00A9\u2120]"," "); }

        static object Json(byte[] bytes) {
            return Quiet(()=>new JavaScriptSerializer{MaxJsonLength=Most}.DeserializeObject(Encoding.UTF8.GetString(bytes)),null);
        }
        static object Member(object node,string name) {
            var map=node as Dictionary<string,object>;
            object value=null;
            if(map!=null) map.TryGetValue(name,out value);
            return value;
        }
        static IEnumerable<object> List(object node) { var list=node as object[]; return list??new object[0]; }

        // The number of the one game with this title. None when no title is the same: a wrong cover is worse than a drawn one.
        internal static string Match(byte[] answer,string title) {
            string wanted=Plain(title);
            if(wanted=="") return null;
            var same=List(Member(Json(answer),"items")).Where(item=>Member(item,"type") as string=="app" &&
                Plain(Unmarked(Member(item,"name") as string))==wanted).Select(item=>Convert.ToString(Member(item,"id"),CultureInfo.InvariantCulture))
                .Where(id=>Regex.IsMatch(id,@"\A[1-9]\d{0,9}\z")).Distinct().ToList();
            return same.Count==1 ? same[0] : null;
        }
        const string Store="https://shared.akamai.steamstatic.com/store_item_assets/";
        // Where the store keeps a game's cover and its wide picture; none for an address that is not that of this game.
        internal static Dictionary<Picture,string> Addresses(byte[] answer,string number) {
            var found=new Dictionary<Picture,string>();
            var item=List(Member(Member(Json(answer),"response"),"store_items")).FirstOrDefault(entry=>
                Convert.ToString(Member(entry,"appid"),CultureInfo.InvariantCulture)==number);
            var assets=Member(item,"assets");
            string format=Member(assets,"asset_url_format") as string;
            if(format==null || !Regex.IsMatch(format,@"\Asteam/apps/"+number+@"/\$\{FILENAME\}(?:\?t=\d+)?\z")) return found;
            foreach(var pair in new[]{new KeyValuePair<Picture,string[]>(Picture.Cover,new[]{"library_capsule_2x","library_capsule"}),
                                      new KeyValuePair<Picture,string[]>(Picture.Hero,new[]{"library_hero"})})
                foreach(string name in pair.Value) {
                    string file=Member(assets,name) as string;
                    if(file==null || !Regex.IsMatch(file,@"\A(?:[0-9a-f]{40}/)?[A-Za-z0-9_]+\.(?:jpg|png)\z")) continue;
                    found[pair.Key]=Store+format.Replace("${FILENAME}",file);
                    break;
                }
            return found;
        }
        // Asks for one game. True when it now has a cover.
        internal static bool Ask(Game game) {
            string number=Number(game);
            if(number==null)
                number=Match(Web("https://store.steampowered.com/api/storesearch/?l=english&cc=US&term="+Uri.EscapeDataString(game.Title)),game.Title);
            if(number==null) return false;
            var pictures=Addresses(Web("https://api.steampowered.com/IStoreBrowseService/GetItems/v1/?input_json="+Uri.EscapeDataString(
                "{\"ids\":[{\"appid\":"+number+"}],\"context\":{\"language\":\"english\",\"country_code\":\"US\"},\"data_request\":{\"include_assets\":true}}")),number);
            foreach(var entry in pictures) {
                // A picture already there is kept: the player's, or Steam's.
                if(Find(game,entry.Key)!=null) continue;
                var bytes=Web(entry.Value);
                if(Read(bytes,64)!=null) Keep(game.Key,entry.Key,entry.Value.Contains(".png")?".png":".jpg",bytes);
            }
            return Find(game,Picture.Cover)!=null;
        }
        static byte[] Fetch(string address) {
            ServicePointManager.SecurityProtocol|=SecurityProtocolType.Tls12;
            var request=(HttpWebRequest)WebRequest.Create(address);
            // Nothing about the player or this program: the title of the game is in the address, and that is all.
            request.UserAgent="game-cover-search";
            request.AllowAutoRedirect=false;
            request.Timeout=request.ReadWriteTimeout=10000;
            using(var response=request.GetResponse())
            using(var stream=response.GetResponseStream())
            using(var copy=new MemoryStream()) {
                var part=new byte[65536];
                int read;
                while((read=stream.Read(part,0,part.Length))>0) {
                    copy.Write(part,0,read);
                    if(copy.Length>Most) return new byte[0];
                }
                return copy.ToArray();
            }
        }
    }
}
