// Real DX12 capture and independent temporal/pose checks for the fine grid.
#include "bridge12_for_tests.h"
#include "apps/grid_diagnostics.h"
#include "cloud_scene.h"
#include "core/depth_cloud.h"
#include <limits>

using namespace sj3d;
using namespace sj3d::test;
namespace {
SignalFrame original(uint64_t n) {
    return {{3,2,1,true,false,42},n,n*10,1,640,360,28,0,640,360,false,FollowMode::Admitted,n*4};
}
AureaGrid stripes(int shift) {
    AureaGrid grid{};
    for(int k=0;k<2;k++) {
        auto& b=grid[k];
        b.key=127+k;
        b.priority=3-k;
        for(int i=0;i<192;i++) {
            const bool raised=i%16>=5+shift && i%16<10+shift;
            b.pixels[i]={raised?0x0b0b0bu:0x030303u,raised?.6f:.2f};
        }
    }
    return grid;
}
}

TEST(aurea_gpu_reads_independent_texels_and_masks_native_ui) {
    Game12 game;
    auto sensor=std::make_unique<Signals12>();
    if(!sensor->open(game.device.Get(),GetCurrentProcessId())) { CHECK(false);return; }
    MotionChannel reader;
    CHECK(reader.attach(GetCurrentProcessId(),1));
    auto scratch=std::make_unique<MotionGrid>();
    constexpr int width=640,height=360;
    constexpr auto state=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    uint64_t n=0;
    for(bool rev:{true,false})for(bool flip:{false,true}) {
        const auto run=[&](int count,int shift,bool mask=false,bool reject=false,bool bare=false) {
            std::vector<uint32_t> rgb(width*height),ui(width*height,mask?0x28000000u:0);
            std::vector<float> z(width*height,rev?.2f:.8f);
            for(int k=0;k<count;k++) {
                const int x0=2+3*(k%6),y0=2+4*(k/6);
                // The global centres are even. Only this height bump is
                // visible on that grid. All colour samples there are black.
                z[(y0*24+10)*width+x0*32+14]=rev?.6f:.4f;
                // The 320 grid reads odd positions, including a moving bar
                // completely invisible at the original 160 centres.
                for(int y=0;y<12;y++)for(int x=0;x<16;x++) {
                    const int u=x0*32+2*x+1,v=y0*24+2*y+1;
                    const bool raised=x>=5+shift && x<10+shift;
                    const float q=raised?.6f:.2f;
                    z[v*width+u]=rev?q:1-q;
                    rgb[(flip?height-v:v)*width+u]=raised?0x0b0b0bu:0x030303u;
                }
            }
            const auto c=game.texture(width,height,DXGI_FORMAT_R8G8B8A8_UNORM,D3D12_RESOURCE_FLAG_NONE,
                                      rgb.data(),4,D3D12_RESOURCE_STATE_COMMON);
            const auto depth=game.texture(width,height,DXGI_FORMAT_R32_TYPELESS,D3D12_RESOURCE_FLAG_NONE,
                                          z.data(),4,state);
            const auto layer=game.texture(width,height,DXGI_FORMAT_R8G8B8A8_UNORM,D3D12_RESOURCE_FLAG_NONE,
                                          ui.data(),4,state);
            auto info=original(++n);
            info.source.reversed=rev;
            info.source.flip=flip;
            if(bare)info.source.writer=0;
            game.begin();
            CHECK(sensor->record(game.device.Get(),game.list.Get(),info,c.Get(),depth.Get(),layer.Get(),true,true));
            game.run();
            sensor->submitted(n);
            if(reject)sensor->reject(n);
            game.finish();
            sensor->collect(n);
            unsigned received=0,gaps=0;
            reader.drain(*scratch,[&](const MotionGrid& g){
                ++received;
                CHECK(g.tag.valid() && g.tag.picture==n && g.tag.stamp==info.stamp);
                CHECK(g.tag.writer==1 && g.tag.writer!=info.source.writer);
                CHECK(g.tag.blocks==sensor->proof(n).cloud.aurea.blocks);
                if(g.tag.blocks)CHECK(g.fine[0].key && g.fine[0].priority);
                CHECK(g.pixels[0].z==z[0]);
            },[&]{++gaps;});
            CHECK(received==unsigned(!reject && !bare) && gaps==unsigned(reject || bare));
            return sensor->proof(n).cloud.aurea;
        };
        // Start this pair without a geometry-only change from a flat
        // admitted frame, which must quarantine the reference.
        CHECK(!run(0,0,false,true).blocks);
        auto a=run(1,0);
        CHECK(a.blocks==1 && a.edges==24 && a.peaks==1 && !a.paired);
        const auto b=run(1,1);
        CHECK_MSG(b.paired==1 && b.confirmed==1,"paired=%u confirmed=%x peaks=%x edges=%u",
                  b.paired,b.confirmed,b.peaks,b.edges);
        CHECK(!run(1,0,true).blocks);
        CHECK(run(12,0).blocks==8);
        CHECK(!run(1,0,false,true).blocks);
        CHECK(!run(1,1).paired);
        CHECK(!run(1,0,false,false,true).blocks);
        CHECK(!run(1,1).paired);
        CHECK(!run(0,0,false,true).blocks);
        CHECK(!run(0,0).blocks);
        // A geometry-only transition from a flat frame must prevent the
        // next frame from treating that changed surface as a reference.
        CHECK(!run(1,0).paired);
        CHECK(!run(1,1).paired);
    }
    CHECK(!game.complaints());
}

TEST(aurea_split_msaa_keeps_the_writer_keys_and_checks_the_join) {
    Game12 game;
    auto sensor=std::make_unique<Signals12>();
    if(!sensor->open(game.device.Get(),GetCurrentProcessId())) { CHECK(false);return; }
    D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS q{DXGI_FORMAT_D32_FLOAT,4};
    check(game.device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,&q,sizeof q),"MSAA support");
    if(!q.NumQualityLevels) { std::printf("    MSAA x4 unavailable\n");return; }
    constexpr int width=640,height=360;
    D3D12_CLEAR_VALUE clear{};
    clear.Format=q.Format;
    clear.DepthStencil.Depth=.2f;
    const auto depth=game.texture(width,height,DXGI_FORMAT_R32_TYPELESS,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                                  nullptr,0,D3D12_RESOURCE_STATE_DEPTH_WRITE,q.SampleCount,&clear);
    const D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_DSV,1};
    ComPtr<ID3D12DescriptorHeap> heap;
    check(game.device->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&heap)),"DSV heap");
    const auto handle=heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
    dsv.Format=q.Format;
    dsv.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2DMS;
    game.device->CreateDepthStencilView(depth.Get(),&dsv,handle);
    std::vector<uint32_t> rgb(width*height);
    for(int y=52;y<68;y++)for(int x=74;x<84;x++)rgb[y*width+x]=0x0b0b0b;
    const auto colour=game.texture(width,height,DXGI_FORMAT_R8G8B8A8_UNORM,D3D12_RESOURCE_FLAG_NONE,
                                   rgb.data(),4,D3D12_RESOURCE_STATE_COMMON);
    const D3D12_RECT rect{74,52,84,68};
    game.begin();
    game.list->ClearDepthStencilView(handle,D3D12_CLEAR_FLAG_DEPTH,.2f,0,0,nullptr);
    // The test draws a patch using a second clear value on purpose. Limit
    // the fast-clear optimisation warning to this fixture instruction.
    ComPtr<ID3D12InfoQueue> debug;
    check(game.device.As(&debug),"debug queue");
    D3D12_MESSAGE_ID fastClear=D3D12_MESSAGE_ID_CLEARDEPTHSTENCILVIEW_MISMATCHINGCLEARVALUE;
    D3D12_INFO_QUEUE_FILTER filter{};
    filter.DenyList.NumIDs=1;
    filter.DenyList.pIDList=&fastClear;
    check(debug->PushStorageFilter(&filter),"test rectangle");
    game.list->ClearDepthStencilView(handle,D3D12_CLEAR_FLAG_DEPTH,.6f,0,1,&rect);
    debug->PopStorageFilter();
    game.barrier(depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,D3D12_RESOURCE_STATE_COPY_DEST);
    game.run();
    for(uint64_t n=1;n<=4;n++) {
        auto f=original(n);
        f.follow=n==4?FollowMode::Search:FollowMode::Watch;
        game.begin();
        CHECK(sensor->record(game.device.Get(),game.list.Get(),f,nullptr,depth.Get(),nullptr,false,false));
        game.run();
        game.begin();
        if(n==2)++f.stamp;
        const bool ok=sensor->record(game.device.Get(),game.list.Get(),f,colour.Get(),nullptr,nullptr,true,false);
        CHECK(ok==(n!=2));
        if(!ok) {
            --f.stamp;
            CHECK(!sensor->record(game.device.Get(),game.list.Get(),f,colour.Get(),nullptr,nullptr,true,false));
        }
        game.run();
        game.finish();
        if(!ok)continue;
        sensor->submitted(n);
        sensor->collect(n);
        const auto proof=sensor->proof(n);
        CHECK(!proof.maintained);
        const auto& r=proof.cloud.aurea;
        CHECK_MSG(r.blocks==1 && r.peaks==1 && r.edges>12,"blocks=%u peaks=%x edges=%u",r.blocks,r.peaks,r.edges);
        if(n==3)CHECK(!r.paired);
    }
    CHECK(!game.complaints());
}

TEST(aurea_time_requires_same_footprint_source_and_receipt) {
    auto h=std::make_unique<SignalHistory>();
    const auto now=corridor(1),old=corridor(0);
    for(int fault=0;fault<=18;++fault) {
        h->reset();
        auto a=stripes(0),b=stripes(1);
        std::swap(b[0],b[1]);
        auto f=original(2);
        h->append(original(1),old,fault==15?nullptr:&a);
        switch(fault) {
        case 1: ++f.picture;break;
        case 2: ++f.source.writer;break;
        case 3: ++f.source.token;break;
        case 4: ++f.source.resource;break;
        case 5: ++f.source.epoch;break;
        case 6: ++f.generation;break;
        case 7: f.stamp=4;break;
        case 8: f.tick=111;break;
        case 9: f.source.flip=true;break;
        case 10: b[0].key=b[1].key;break;
        case 11: b[0].key=301;break;
        case 12: h->reset();break;
        case 13: b[0].key=231;b[1].key=232;break;
        case 14: f.source.reversed=false;break;
        case 16: for(int k=0;k<2;k++)for(auto& p:b[k].pixels)p.rgb|=0xff000000u;break;
        case 17: for(int k=0;k<2;k++)for(auto& p:b[k].pixels)p.z=std::numeric_limits<float>::quiet_NaN();break;
        case 18: for(int k=0;k<2;k++)for(int i=0;i<192;i++)b[k].pixels[i].z=a[k].pixels[i].z;break;
        }
        h->append(f,now,&b);
        const auto& r=h->motion().cloud.aurea;
        if(!fault)CHECK(r.confirmed==3 && r.paired==2 && r.edges==48);
        else CHECK(!r.confirmed && !r.used);
        if(fault && fault<=15)CHECK(!r.paired);
    }
}

TEST(aurea_fine_pose_requires_two_independent_blocks_and_both_channels) {
    const cloud::View view{80,80,1,true,false};
    const cloud::Pose pan{{0,.0125f,0},{}};
    AureaGrid old{},now{};
    for(int k=0;k<2;k++) {
        auto& b=old[k];
        b.key=127+k;
        b.priority=2-k;
        for(unsigned i=0;i<b.pixels.size();i++) {
            const unsigned h=(i+1)*2654435761u;
            b.pixels[i]={(h^(h>>11))&0xffffffu,.2f+.002f*float(h>>24)};
        }
        now[k]=b;
        for(int y=0;y<12;y++)for(int x=0;x<14;x++)now[k].pixels[y*16+x]=b.pixels[y*16+x+2];
    }
    for(int fault=0;fault<8;fault++) {
        auto test=now;
        CloudProof r;
        r.opening=1u<<5;
        r.aurea.confirmed=3;
        if(fault==1)r.aurea.confirmed=1;
        if(fault==2)r.opening=1u<<4;
        if(fault==3)test[0].key=129;
        for(int i=0;i<192;i++) {
            auto& p=test[0].pixels[i];
            if(fault==4)p.z=old[0].pixels[i].z;
            if(fault==5)p.rgb=old[0].pixels[i].rgb;
            if(fault==6)p.rgb|=0xff000000u;
            if(fault==7)p.z=std::numeric_limits<float>::quiet_NaN();
        }
        CHECK(cloud::fine_motion(old,test,view,pan,r)==!fault);
        if(!fault)CHECK(r.aurea.rays>=40 && r.aurea.rays<=384);
    }
}

TEST(aurea_can_supply_missing_support_but_not_overrule_a_conflict) {
    // All zones follow a pan. In zone 5 only one coarse block is sharp
    // enough for the local selector. Independent fine silhouettes occupy
    // two blocks. They must both follow the same fitted motion.
    const cloud::View view{80,80,1,true,false};
    const cloud::Pose pan{{.002f,.0125f,0},{}};
    SignalGrid old{},now{};
    for(int y=0;y<90;y++)for(int x=0;x<160;x++) {
        const int i=y*160+x;
        const unsigned h=unsigned(i+1)*2654435761u;
        old[i]={(h^(h>>11))&0xffffffu,.2f+.002f*float(h>>24)};
        if(x>=36 && x<84 && y>=26 && y<64 && !(x>=59 && x<63 && y>=44 && y<46))
            old[i].z=.4f+float(x+2*y)/8192;
    }
    for(int y=0;y<90;y++)for(int x=0;x<160;x++) {
        const auto p=pan.apply(view.ray(x,y));
        float u=0,v=0;
        view.project(p,u,v);
        const int j=std::clamp(int(v+.5f),0,89)*160+std::clamp(int(u+.5f),0,159);
        now[y*160+x]={old[j].rgb,old[j].z*p.z};
    }
    auto before=stripes(0),after=stripes(-2);
    for(int k=0;k<2;k++)for(int i=0;i<192;i++) {
        // A row-dependent shift provides evidence on the vertical axis.
        const int x=i%16,y=i/16;
        const auto texel=[&](int u) {
            const bool raised=u>=6+y%2 && u<11+y%2;
            return SignalPixel{raised?0x0b0b0bu:0x030303u,raised?.6f:.2f};
        };
        before[k].pixels[i]=texel(x);
        after[k].pixels[i]=texel(x+2);
    }
    auto h=std::make_unique<SignalHistory>();
    h->append(original(1),old,&before);
    h->append(original(2),now,&after);
    const auto evidence=h->motion().cloud.aurea;
    CHECK(evidence.confirmed==3);
    for(int fault=0;fault<6;fault++) {
        CloudProof r;
        r.opening=1u<<5;
        r.scale=1;
        r.yaw=pan.rotation.y;
        r.pitch=pan.rotation.x;
        r.aurea=evidence;
        auto input=now;
        if(fault==1)r.aurea.confirmed=1;
        if(fault==2)r.opening|=1;
        if(fault==3)for(int y=0;y<30;y++)for(int x=0;x<40;x++)input[y*160+x].z=old[y*160+x].z;
        if(fault==4)for(int y=30;y<60;y++)for(int x=40;x<80;x++)input[y*160+x].rgb=old[y*160+x].rgb;
        const bool ok=cloud::refine(old,input,original(2),r,fault==5?nullptr:&before,&after);
        CHECK_MSG(ok==!fault && r.aurea.used==ok,"fault=%d blocks=%x rays=%u support=%x fine=%u",
                  fault,r.blocks,r.rays,r.supported,r.aurea.rays);
    }
}

namespace {
void textured_surface(SignalGrid& grid) {
    for(unsigned i=0;i<grid.size();++i) {
        unsigned h=(i+1)*2654435761u;
        h^=h>>16;
        h*=2246822519u;
        h^=h>>13;
        grid[i]={(h^(h>>11))&0xffffffu,.5f+.0002f*float(h>>24)};
    }
}
}

TEST(aurea_local_translation_requires_independent_depth_and_colour) {
    const cloud::View view{80,80,1,true,false};
    SignalGrid old{},now{};
    textured_surface(old);
    for(int fault=0;fault<6;fault++) {
        now=old;
        for(int y=60;y<90;y++)for(int x=120;x<159;x++) {
            const int i=y*160+x;
            now[i]=old[i+1];
            if(fault==1)now[i].z=old[i].z;
            if(fault==2)now[i].rgb=old[i].rgb;
            if(fault==3)now[i].rgb|=0xff000000u;
            if(fault==4 && ((x+y)&1))now[i]=old[i-1];
            if(fault==5)now[i].rgb=old[i-1].rgb;
        }
        CHECK(cloud::independent_motion(old,now,view,{},11)==!fault);
        CHECK(!cloud::independent_motion(old,now,view,{},10));
        // A displacement explained by the camera isn't local motion.
        CHECK(!cloud::independent_motion(old,now,view,{{},{.024f,0,0}},11));
    }
}

TEST(aurea_recheck_needs_all_regions_in_both_directions) {
    const cloud::View view{80,80,1,true,false};
    const cloud::Pose pan{{},{.024f,0,0}};
    SignalGrid old{},now{};
    textured_surface(old);
    for(int i=0;i<160*90;i++)now[i]=old[i%160==159?i-159:i+1];
    CHECK(cloud::review_motion(old,now,view,pan));
    CHECK(cloud::review_motion(now,old,view,{{},{-.024f,0,0}}));
    for(int k=0;k<12;k++)for(int fault=0;fault<3;fault++) {
        auto bad=now;
        for(int y=0;y<30;y++)for(int x=0;x<40;x++) {
            const int i=(30*(k/4)+y)*160+40*(k%4)+x;
            if(fault==0)bad[i].z=old[i].z;
            if(fault==1)bad[i].rgb=old[i].rgb;
            if(fault==2)bad[i].rgb|=0xff000000u;
        }
        CHECK_MSG(!cloud::review_motion(old,bad,view,pan),"region=%d fault=%d",k,fault);
    }
}

TEST(aurea_local_veto_permits_only_one_new_adjacent_map) {
    using M=FollowMode;
    auto history=std::make_unique<SignalHistory>();
    // Physical blocks sampled as the camera reverses in the corridor.
    constexpr int keys[]={184,7,218,129,28,75,238,37};
    for(int i=0;i<=25;i++) {
        auto f=original(i+1);
        if(i)f.follow=history->mapped(1)?M::Map:M::Watch;
        const auto grid=corridor(float(i<20?i:40-i),0.f,-.006f);
        AureaGrid fine{};
        for(int k=0;k<8;k++) {
            auto& b=fine[k];
            b.key=keys[k]+1;
            b.priority=8-k;
            for(int p=0;p<192;p++) {
                const int x=keys[k]%20*8+(p%16)/2,y=keys[k]/20*6+p/32;
                b.pixels[p]=grid[y*160+x];
            }
        }
        if(i==25) {
            auto coarse=std::make_unique<SignalHistory>(*history);
            coarse->append(f,grid);
            CHECK(!coarse->motion().cloud.review && !coarse->mapped(1));
        }
        history->append(f,grid,&fine);
    }
    const auto& veto=history->motion().cloud;
    CHECK(veto.review==(1u<<10) && !(veto.review&veto.persistent));
    CHECK(veto.aurea.regions&veto.persistent);
    CHECK(!veto.streak && !history->motion().maintained);
    CHECK(history->mapped(1) && !history->mapped(2));
    const auto repeated=corridor(15.f,0.f,-.006f);
    for(int fault=0;fault<=12;fault++) {
        auto trial=std::make_unique<SignalHistory>(*history);
        auto f=original(27);
        f.follow=M::Map;
        switch(fault) {
        case 1:f.follow=M::Watch;break;
        case 2:f.stamp=0;break;
        case 3:f.stamp=original(26).stamp;break;
        case 4:++f.source.epoch;break;
        case 5:++f.source.resource;break;
        case 6:++f.source.token;break;
        case 7:++f.source.writer;break;
        case 8:++f.picture;break;
        case 9:f.tick=original(25).tick+101;break;
        case 10:++f.generation;break;
        case 11:f.source.flip=true;break;
        case 12:f.source.reversed=false;break;
        }
        trial->append(f,repeated);
        const auto& r=trial->motion().cloud;
        CHECK_MSG(r.rechecked==(fault?0u:veto.review),"fault=%d mask=%x",fault,r.rechecked);
        CHECK(!r.review && !r.restored && !trial->motion().maintained);
        f=original(28);
        f.follow=M::Map;
        trial->append(f,repeated);
        CHECK(!trial->motion().cloud.rechecked && !trial->motion().maintained);
    }
}

TEST(aurea_motion_archive_is_optional_bounded_and_keeps_adjacent_originals) {
    namespace fs=std::filesystem;
    using Archive=MotionArchive;
    const auto id=(LONG64(GetCurrentProcessId())<<32)|GetTickCount();
    ProbeChannel probes;
    MotionChannel writer;
    GridDiagnostics worker;
    CHECK(probes.create(id) && writer.create(id));
    CHECK(worker.start(id,1,{}));
    worker.close();
    CHECK(!writer.requested(1));
    writer.close();
    const auto folder=fs::temp_directory_path()/("SyPlay-motion-"+std::to_string(id));
    if(!fs::create_directory(folder)) { CHECK(false);return; }
    CHECK(worker.start(id,1,folder));
    // The probe reader can be running before the signal tap exists.
    for(int i=0;i<200 && fs::is_empty(folder);i++)Sleep(5);
    CHECK(writer.create(id));
    for(int i=0;i<200 && !writer.requested(1);i++)Sleep(5);
    CHECK(writer.requested(1) && !writer.requested(2));
    const auto grid=std::make_unique<SignalGrid>();
    textured_surface(*grid);
    const auto fine=stripes(0);
    for(unsigned i=1;i<=8;i++) {
        auto f=original(i);
        MotionProof p;
        if(i==6) p.cloud.review=p.cloud.colour=0x800;
        if(i==7) p.cloud.rechecked=0x800;
        if(i==8) { p.cloud.opening=4; f.source.writer=77; }
        writer.push(f,p,*grid,i==6?&fine:nullptr);
    }
    worker.close();
    CHECK(!writer.requested(1));
    std::string log;
    worker.flush([&](const std::string& line){log+=line+"\n";});
    CHECK_MSG(log.find("Depth motion: saved 1, missed 0")!=log.npos,"%s",log.c_str());
    auto window=std::make_unique<Archive::Window>();
    Archive::Header h;
    unsigned files=0;
    for(const auto& item:fs::recursive_directory_iterator(folder)) {
        if(item.path().extension()!=".sjmotion")continue;
        ++files;
        const auto path=item.path();
        const bool ok=Archive::read(path,h,*window);
        CHECK(ok);
        if(!ok)continue;
        CHECK(h.kind==Archive::Request && h.target==4 && h.count==6);
        CHECK(window->front().tag.picture==2 && window->back().tag.rechecked==0x800);
        const auto& g=(*window)[4];
        CHECK(g.tag.picture==6 && g.tag.writer==1 && g.tag.review==0x800);
        CHECK(g.pixels[222].z==(*grid)[222].z && g.fine[1].key==fine[1].key);
        CHECK(!window->back().fine[1].key && !(window->back().tag.flags&MotionTag::Fine));
        { std::fstream f(path,std::ios::binary|std::ios::in|std::ios::out);
          f.seekp(-1,std::ios::end);f.put('x'); }
        CHECK(!Archive::read(path,h,*window));
    }
    CHECK(files==1);
    Archive archive(folder);
    auto& a=window->front();
    a.tag.colour=2;
    for(uint64_t i=0;i<21;i++) {
        a.tag.picture=10+i*2;
        a.tag.tick=1000+i*1000;
        a.tag.stamp=a.tag.picture;
        archive.observe(a);
        ++a.tag.picture;
        ++a.tag.stamp;
        archive.observe(a);
        archive.gap();
    }
    CHECK(!archive.failed() && archive.saved()==Archive::limits[Archive::Refusal]);
    // The survey budget has run out. Keep the veto and the following
    // fresh decision anyway, including overlapping transition windows.
    for(unsigned i=0;i<5;++i){
        a.tag.picture=200+i;a.tag.tick=30000+9*i;a.tag.stamp=500+i;
        a.tag.follow=unsigned(FollowMode::Map);
        a.tag.flags=MotionTag::Regional | (i==2 ? 0u : unsigned(MotionTag::Maintained));
        a.tag.colour=i==2?4:0;
        archive.observe(a);
    }
    archive.gap();
    CHECK(archive.saved()==Archive::limits[Archive::Refusal]+2);
    for(const auto& name:{"202-502.sjmotion","203-503.sjmotion"}) {
        const auto ok=Archive::read(folder/name,h,*window);
        CHECK(ok);
        if(ok)CHECK(h.kind==Archive::Transition && h.target>0 && h.count==h.target+2);
    }
    for(const auto& entry:fs::recursive_directory_iterator(folder))
        if(entry.path().extension()==".sjmotion")fs::remove(entry.path());
    for(const auto& entry:fs::directory_iterator(folder))fs::remove(entry.path());
    fs::remove(folder);
}
