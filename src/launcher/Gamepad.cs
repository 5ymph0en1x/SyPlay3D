using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;

namespace SyPlay {
    [Flags]
    internal enum Pad { None=0, Up=1, Down=2, Left=4, Right=8, Choose=16, Back=32, Previous=64, Next=128, Play=256 }

    // The controller, for the sofa in front of the projector. Read away from the window's thread, and only while Wanted:
    // the launcher is in front and no game runs. Xbox controllers go through XInput, PlayStation ones through winmm.
    internal sealed class Gamepad {
        const int Beat=16;                  // ms between two readings
        const int First=420, Repeat=110;    // a direction held: before it repeats, then between two moves
        const int Search=2500;              // an empty place is slow to ask: rarely
        const Pad Directions=Pad.Up|Pad.Down|Pad.Left|Pad.Right;

        [StructLayout(LayoutKind.Sequential)]
        struct XState { public uint Packet; public ushort Buttons; public byte LeftTrigger,RightTrigger; public short LeftX,LeftY,RightX,RightY; }
        [DllImport("xinput1_4.dll")]
        static extern uint XInputGetState(uint index,out XState state);
        [StructLayout(LayoutKind.Sequential)]
        struct JoyState { public uint Size,Flags,X,Y,Z,R,U,V,Buttons,ButtonNumber,Hat,Reserved1,Reserved2; }
        [DllImport("winmm.dll")]
        static extern uint joyGetPosEx(uint index,ref JoyState state);
        [DllImport("winmm.dll",CharSet=CharSet.Unicode)]
        static extern uint joyGetDevCapsW(UIntPtr index,byte[] caps,uint size);

        // What an Xbox controller says. Its stick counts past half its way, on its stronger axis alone.
        internal static Pad FromXbox(int buttons,int x,int y) {
            var pad=(Pad)(buttons&15);      // the cross: up, down, left, right, in this very order
            if((buttons&0x1000)!=0) pad|=Pad.Choose;
            if((buttons&0x2000)!=0) pad|=Pad.Back;
            if((buttons&0x0100)!=0) pad|=Pad.Previous;
            if((buttons&0x0200)!=0) pad|=Pad.Next;
            if((buttons&0x0010)!=0) pad|=Pad.Play;
            return pad|Stick(x/32768.0,y/32768.0);
        }
        // A PlayStation controller as Windows shows it: cross 2nd, circle 3rd, L1 5th, R1 6th, Options 10th.
        internal static Pad FromPlayStation(uint buttons,uint hat,uint x,uint y) {
            var pad=Pad.None;
            if((buttons&0x002)!=0) pad|=Pad.Choose;
            if((buttons&0x004)!=0) pad|=Pad.Back;
            if((buttons&0x010)!=0) pad|=Pad.Previous;
            if((buttons&0x020)!=0) pad|=Pad.Next;
            if((buttons&0x200)!=0) pad|=Pad.Play;
            if(hat<36000) {
                if(hat>=31500 || hat<=4500) pad|=Pad.Up;
                else if(hat<13500) pad|=Pad.Right;
                else if(hat<=22500) pad|=Pad.Down;
                else pad|=Pad.Left;
            }
            return pad|Stick(x/32767.5-1,1-y/32767.5);
        }
        static Pad Stick(double x,double y) {
            if(Math.Max(Math.Abs(x),Math.Abs(y))<.55) return Pad.None;
            return Math.Abs(x)>Math.Abs(y) ? (x>0?Pad.Right:Pad.Left) : (y>0?Pad.Up:Pad.Down);
        }

        // What a reading adds to the one before: a button counts once, when it goes down; a direction held repeats.
        internal sealed class Edges {
            Pad before=Pad.None;
            bool armed;                     // everything was seen released once: a button still held from the game is not a press
            long next;
            public Pad Look(Pad now,long time) {
                if(!armed) {
                    armed=now==Pad.None;
                    before=now;
                    return Pad.None;
                }
                var fresh=now&~before;
                before=now;
                var held=now&Directions;
                if((fresh&Directions)!=0) next=time+First;
                else if(held!=0 && time>=next) { next=time+Repeat; fresh|=held; }
                return fresh;
            }
            public void Forget() { armed=false; before=Pad.None; }
        }

        internal volatile bool Wanted;
        internal volatile bool Present;
        internal volatile bool PlayStation;     // the last one read: its buttons have other names
        readonly Action<Pad> pressed;
        readonly Action<bool> plugged;
        readonly Timer timer;
        readonly Stopwatch clock=Stopwatch.StartNew();
        readonly Edges edges=new Edges();
        readonly long[] retry=new long[8];
        readonly bool[] sony=new bool[4];
        int busy;
        bool family;

        // Both are called on a thread of the pool.
        public Gamepad(Action<Pad> pressed,Action<bool> plugged) {
            this.pressed=pressed;
            this.plugged=plugged;
            timer=new Timer(s=>Look(),null,Beat,Beat);
        }
        public void Stop() { timer.Dispose(); }

        void Look() {
            if(Interlocked.Exchange(ref busy,1)!=0) return;
            try {
                if(!Wanted) { edges.Forget(); return; }
                long now=clock.ElapsedMilliseconds;
                bool there=false;
                var pad=Read(now,ref there);
                if(there!=Present || (there && family!=PlayStation)) { Present=there; PlayStation=family; edges.Forget(); plugged(there); }
                var fresh=edges.Look(pad,now);
                if(fresh!=Pad.None) pressed(fresh);
            } catch(DllNotFoundException) { timer.Dispose(); }
              catch(EntryPointNotFoundException) { timer.Dispose(); }
            finally { Interlocked.Exchange(ref busy,0); }
        }
        Pad Read(long now,ref bool there) {
            var pad=Pad.None;
            for(uint i=0;i<4;++i) {
                if(now<retry[i]) continue;
                XState state;
                if(XInputGetState(i,out state)==0) {
                    there=true;
                    family=false;
                    pad|=FromXbox(state.Buttons,state.LeftX,state.LeftY);
                } else retry[i]=now+Search;
            }
            for(uint i=0;i<4;++i) {
                if(now<retry[4+i]) continue;
                if(!sony[i]) {
                    // Who made it is the first word of its description. Others would be counted twice, or read wrongly.
                    var caps=new byte[728];
                    sony[i]=joyGetDevCapsW((UIntPtr)i,caps,(uint)caps.Length)==0 && BitConverter.ToUInt16(caps,0)==0x054C;
                }
                var state=new JoyState{Size=52,Flags=0xFF};
                if(sony[i] && joyGetPosEx(i,ref state)==0) {
                    family=!there;
                    there=true;
                    pad|=FromPlayStation(state.Buttons,state.Hat,state.X,state.Y);
                } else {
                    sony[i]=false;
                    retry[4+i]=now+Search;
                }
            }
            return pad;
        }
    }
}
