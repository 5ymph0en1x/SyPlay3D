using System;
using System.IO;
using System.Linq;
using System.Net;
using System.Text;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;
using System.Collections.Generic;

namespace SyPlay {
    // ReShade's versions, as its repository lists them. Asked for by a click, never by the launcher itself, and
    // nothing is downloaded: a new ReShade comes with a SyPlay3D that was tested with it.
    internal static class ReShadeNews {
        internal const string Shipped="6.9.1";
        const string Address="https://api.github.com/repos/crosire/reshade/tags?per_page=30";
        const int Most=1024*1024;
        // The checks put an answer of their own here.
        internal static Func<string> Answer=Fetch;

        internal static Version Ask() { return Latest(Answer()); }

        // The highest of the released versions listed; null when the text is not such a list.
        internal static Version Latest(string answer) {
            object[] tags;
            try { tags=new JavaScriptSerializer{MaxJsonLength=Most}.DeserializeObject(answer) as object[]; }
            catch(ArgumentException) { return null; }
            catch(InvalidOperationException) { return null; }
            if(tags==null) return null;
            return tags.OfType<Dictionary<string,object>>().Select(tag=>{
                object name;
                tag.TryGetValue("name",out name);
                var match=Regex.Match(name as string??"",@"\Av(\d{1,4}\.\d{1,4}\.\d{1,4})\z");
                return match.Success ? new Version(match.Groups[1].Value) : null;
            }).Where(version=>version!=null).OrderByDescending(version=>version).FirstOrDefault();
        }

        static string Fetch() {
            ServicePointManager.SecurityProtocol|=SecurityProtocolType.Tls12;
            var request=(HttpWebRequest)WebRequest.Create(Address);
            // GitHub wants a name. It gets nothing about the player, the games or this program.
            request.UserAgent="ReShade-version-check";
            request.Accept="application/vnd.github+json";
            request.AllowAutoRedirect=false;
            request.Timeout=request.ReadWriteTimeout=10000;
            using(var response=request.GetResponse())
            using(var stream=response.GetResponseStream())
            using(var reader=new StreamReader(stream,Encoding.UTF8)) {
                var text=new char[Most];
                int length=reader.ReadBlock(text,0,text.Length);
                return length<text.Length ? new string(text,0,length) : "";
            }
        }
    }
}
