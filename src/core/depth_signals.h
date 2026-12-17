#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace sj3d {

// The renderer receives no sensor grids. An opt-in diagnostic session
// can record short runs of adjacent originals on the engine worker.
constexpr int kSignalWidth=160,kSignalHeight=90;
struct SignalPixel { uint32_t rgb; float z; }; // high byte marks native UI
static_assert(sizeof(SignalPixel)==8);
using SignalGrid=std::array<SignalPixel,kSignalWidth*kSignalHeight>;

// Private DX12 readback suffix. Coordinates follow Z. The gather aligns
// colour (including its UI mask) before writing a block, even for flipped Z.
struct AureaBlock {
    static constexpr int width=16,height=12,cols=20,rows=15;
    uint32_t key,priority; // 1 + row-major block index, zero when inactive
    std::array<SignalPixel,width*height> pixels;
    unsigned region() const { return (key-1)/cols/5*4+(key-1)%cols/5; }
};
using AureaGrid=std::array<AureaBlock,8>;
static_assert(sizeof(AureaBlock)==193*sizeof(SignalPixel) && sizeof(AureaGrid)==8*193*8);
static_assert(AureaBlock::cols*AureaBlock::width==2*kSignalWidth &&
              AureaBlock::rows*AureaBlock::height==2*kSignalHeight);

struct AureaReport {
    // Bits refer to current saliency slots, never to persistent identities.
    // confirmed requires spatial peaks and two-way colour/Z motion.
    unsigned blocks=0,edges=0,peaks=0,paired=0,confirmed=0,rays=0;
    unsigned regions=0; // 4 x 3 footprint, independent of saliency ranking
    bool used=false;
};

// What the engine's spatial search said about one sampled original. Quiet
// is aligned as a whole but inconclusive elsewhere. It never opens anything.
enum class SurveyReply { Quiet, Still, Strict };

struct SignalOrigin {
    uint64_t epoch=0,resource=0,token=0;
    bool reversed=false,flip=false;
    // Nonzero only on the sole, vetted, stamped cross-queue source.
    uintptr_t writer=0;
};
// Local to the capture process. None of these fields are shared wire data.
enum class FollowMode { Off, Admitted, Maintain, Watch, Search, Reacquire, Continue, Reconnect, Map };
constexpr bool surface_trial(FollowMode mode) {
    return mode==FollowMode::Continue || mode==FollowMode::Reconnect;
}
constexpr bool conditional(FollowMode mode) {
    return mode==FollowMode::Maintain || mode==FollowMode::Reacquire || mode==FollowMode::Map || surface_trial(mode);
}
enum class FollowResult {
    Missing, Identity, Receipt, Gap, Conflict, Motion, Registration, Timing, Building, Ready, Moving, Still,
    Preserved, Mapped, Believed
};
// CPU-only diagnostics. Never shared with the renderer.
enum class CloudResult { Off, Seed, Gap, Sparse, Singular, Pose, Overlap, Colour, Alignment, Conflict, Building, Ready, Still, Accepted };
const char* cloud_name(CloudResult result);
enum class BubbleCheck : unsigned {
    None, Candidate, Expired, Coverage, Support, Alignment, Seed, Partial, Restored
};
enum class WakeCheck : unsigned { None, Requested, Unavailable, First, Restored, Refused, Waiting };
struct CloudProof {
    uint64_t wake_from=0;
    unsigned wake_support=0;
    WakeCheck wake=WakeCheck::None;
    CloudResult result=CloudResult::Off;
    unsigned inliers=0, regions=0, revealed=0, witnesses=0;
    float dx=0,dy=0,dz=0, yaw=0,pitch=0,roll=0;
    unsigned streak=0;
    // Masks use the same 4 x 3 sensor partition as regions. A failed
    // local test never prevents us from measuring the remaining cells.
    unsigned geometry=0, opening=0, colour=0, offset=0;
    unsigned bracketed=0, persistent=0;
    unsigned excluded=0; // partial continuation of this original only
    unsigned joint=0; // pose wins on both channels in these disputed regions
    bool renewed=false,relative_tested=false,relative=false;
    float scale=0; // inverse-depth units used by the fitted camera translation
    unsigned temporal_tested=0,temporal=0;
    // A soft veto can request one new copy. No right to present travels
    // with the request. Each mask names regions, never saliency slots.
    unsigned review=0,rechecked=0,restored=0,independent=0;
    // dense_tested and dense are sensor regions. blocks and supported
    // index the 5 x 5 subgrid of the single disputed region, row-major.
    unsigned dense_tested=0,blocks=0,rays=0,supported=0,dense=0;
    AureaReport aurea{};
    bool joint_view=false;
    unsigned veto() const { return geometry | opening | colour | offset; }
    // Optional on a current, stamped, region-capable pair. Only masks,
    // never geometry or permission to present, survive a private trial.
    unsigned isolated=0, rebuilt=0, witnesses3d=0;
    unsigned carried=0, handover=0;
    bool crossing=false;
    // Same-token bubble checks. A trace contains the current support,
    // refusal stage and final disposition, never an old frame id.
    BubbleCheck local_test=BubbleCheck::None;
    unsigned local_support=0;
    bool angular=false; // both channels independently confirmed low parallax
};
const char* follow_name(FollowResult result);
struct MotionProof {
    // Independent stationary-camera test in laboratory B. A request
    // never implies permission to publish the next original.
    enum class Rest { Off, Chain, Change, Fit, Support, Alignment, Seed, Ready, Held, Phase };
    Rest rest=Rest::Off;
    unsigned rest_cells=0,period=0;
    enum class Phase { None, Learning, Invalid, Loop, Changed, Depth, Colour, Ready, Unavailable };
    Phase phase=Phase::None;
    // Sensor order, just like CloudProof. Prediction is a sector check,
    // never a source of depth samples for the bridge or the renderer.
    unsigned phase_mask=0,predicted=0,prediction_used=0;
    unsigned fresh_cells=0,joint_cells=0;
    // A still track without votes. Asked and First never reach an eye.
    enum class Cold : unsigned { None, Asked, First, Held, Expired, Refused };
    Cold cold=Cold::None;
    uint64_t cold_from=0; // the sampled original named by the last reply
    uint32_t moved=0, matched=0, regions=0;
    uint32_t candidates=0, supported=0, persistent=0;
    uint32_t tracked=0, moving=0;
    bool adjacent=false, maintained=false;
    // Why the depth is, or is not, still believed (see conviction.h).
    struct Conviction { float level=0,evidence=0,impossible=0,worst=0,likeness=0; unsigned verdict=0; bool tested=false,held=false,denied=false; } belief{};
    FollowResult result=FollowResult::Missing;
    CloudProof cloud{};
    bool coherent() const;
};
struct SignalFrame {
    SignalOrigin source{};
    uint64_t picture=0,tick=0;
    uint32_t generation=0,width=0,height=0,format=0,space=0,dw=0,dh=0;
    bool sampled=false;
    FollowMode follow=FollowMode::Off;
    uint64_t stamp=0;
    bool regional=false; // full private snapshot and an opted-in reader
    bool spatial=false;  // v3 surface reader on this generation
};

struct DepthSignals {
    uint64_t picture=0,tick=0,token=0,resource=0,reference=0,elapsed=0;
    uint32_t generation=0,edges=0,overlap=0,compared=0;
    bool flip=false;
    float occupied=0,stable=-1,retained=-1,brightness=0,contrast=0,at_edges=-1,relative=-1;
    float before=-1,current=-1,after=-1;
    std::string report() const;
};

// One original of lookahead, no delay to either eye. Keep the last actual
// probe as a fallback for depth-only comparisons during flat intervals.
// A missing direct neighbour is never replaced by a more distant colour.
class SurfaceMemory;
namespace conviction { class Belief; }
struct SurfaceHints;
struct ProbeTag;

class SignalHistory {
    struct Frame {
        SignalFrame info{};
        SignalGrid grid;
    };
    Frame frames_[3];
    unsigned last_=0,previous_=1,baseline_=2;
    // Indices of unmasked contours for the delayed three-colour comparison.
    // Compute intrinsic and contrast data once, before the next original.
    std::array<uint16_t,2*kSignalWidth*kSignalHeight> contours_;
    std::optional<DepthSignals> pending_;
    MotionProof proof_{};
    bool anchored_=false;
    // Admission establishes identity only. Search has its own chain of
    // fresh, joined observations, independent of the short hold.
    SignalFrame admitted_{};
    // A replacement may start a new search only if a verified, physically
    // continuous submission established its identity. No score is inherited.
    uint64_t replacement_=0;
    bool relink_=false;
    uint64_t last_stamp_=0;
    static constexpr unsigned required=3;
    unsigned streak_=0;
    bool fresh_=false,conflict_=false;
    Frame older_; // independent of the sparse diagnostic probe history
    SignalGrid locked_; // fixed during rest, never a texture for display
    SignalFrame locked_info_{};
    // Independent of validation and search. Each signed depth contour
    // carries the age of its local correspondence, saturated at required.
    // A disoccluded edge starts at zero while distant surfaces can persist.
    using Ages=std::array<uint8_t,2*kSignalWidth*kSignalHeight>;
    Ages ages_{};
    bool continuous_=false;
    struct RestHistory {
        Frame anchor;
        std::array<uint8_t,32*18> ages{};
        uint32_t revision=0;
        unsigned pairs=0;
        // Only laboratory B needs the dense ring. Keep it off the stack,
        // local to this history and independently copyable on the bench.
        static constexpr unsigned max_period=16;
        std::vector<SignalGrid> samples;
        std::array<unsigned,max_period> twice{};
        uint64_t seen=0;
        unsigned lag=0,mask=0,run=0;
        // The same proof, learned on private originals of a track that was
        // admitted before. It only becomes a request once the worker has
        // confirmed, independently, a sample taken inside this very chain.
        // Any refused pair drops the sample and the reply together.
        struct Cold {
            SignalFrame sample{};
            uint64_t picture=0,tick=0; // the latest answered sample
            uint64_t strict=0;         // when one was last confirmed
            unsigned passed=0;         // consecutive full Maps
        } cold{};
        bool unvoted=false;
        // Silence ends the request. Quiet answers may bridge the phases the
        // survey cannot judge, never beyond the lifetime of a normal vote.
        static constexpr uint64_t reply_ms=400,strict_ms=1800;
        void forget_phase() {
            seen=lag=mask=run=0;
            // Samples and masks are read only after their slot was refilled.
        }
    } rest_{};
    // Without a repeated phase, wait until the whole replay window is known.
    bool rest_ready() const {
        return rest_.cold.picture && rest_.pairs==required && (rest_.lag || rest_.seen>=echoes_.size());
    }
    void stationary_bubbles(uint32_t revision);
    bool request_wake(const ProbeTag& tag,uint64_t anchor);
    bool fresh_phase(bool trial);
    // A validated physical lifetime can be re-observed under a new survey
    // token. No depth, pose, or run of matches transfers to that token.
    SignalFrame mapped_source_{};
    // Only distribution of support survives a local refusal. No pixel,
    // pose or permission to publish lives in this history. A bit at index
    // n requires n+1 adjacent observations of the same sensor region.
    struct RegionHistory {
        std::array<unsigned,required> support{};
        unsigned review=0;
        unsigned recheck=0; // one extra full read after a partial decision
        uint64_t start=0;
        void observe(unsigned mask) {
            for(unsigned n=required-1;n>0;--n) support[n]=support[n-1]&mask;
            support[0]=mask;
        }
        unsigned persistent() const { return support.back(); }
        unsigned isolated=0;
        bool spread() const {
            const unsigned m=persistent();
            return std::popcount(m)>=6 && (m&0xf) && (m&0xf00) && (m&0x111) && (m&0x888);
        }
    } regions_{};
    // An independent three-pair history of visible background motion on
    // a replacement token. No map, pose or measurement is transferred.
    RegionHistory acquisition_{};
    // A request is only a licence to *test* the following full copy.
    // In particular a private success never publishes its own pair.
    // The last verified moving pair supplies a longer sensor baseline.
    // These are sensor samples only. They are never exposed to either eye.
    Frame witness_{};
    CloudProof previous_fit_{};
    unsigned map_run_=0;
    struct LocalProof {
        unsigned mask=0,support=0,steps=0;
        uint64_t start=0;
    } local_{};
    void local_bubbles(const SurfaceHints&, LocalProof prior);
    std::array<std::array<uint64_t,12>,32> prints_{};
    std::array<unsigned,33> echoes_{};
    unsigned cursor_=0,filled_=0;
    bool repeated_sector(const SignalGrid&);
    unsigned private_link_=0; // one request, spent on the very next observation
    void handover(SurfaceMemory& memory,SurfaceHints& out,unsigned prior);
    uint64_t map_stamp_=0;
    bool quarantine_=false; // never learn from a known bad reference
    // This cache always corresponds to frames_[last_] between appends.
    // No frozen baseline or older witness can supply fine samples.
    AureaGrid detail_{};
    bool detailed_=false;
    // Only the latest private survey can be matched to the worker's reply.
    // No depth, pose, or display permission crosses that boundary.
    struct WakeTrial {
        SignalFrame sample{};
        unsigned support=0,passed=0,verified=0;
        bool armed=false;
        SignalFrame renewal{};
        uint64_t anchor=0;
    } wake_{};
    bool wake_pair_=false,rest_pair_=false;
    void wake_bubbles(const SurfaceHints& hints);
    void map_surfaces(const AureaGrid* detail);
    // Across the moments when no stricter examination can answer.
    std::shared_ptr<conviction::Belief> belief_;
    bool carry_=false;
    // The last depth shown to the belief, and the source last accepted by a strict
    // examination. Pictures without a depth come between them and the present.
    SignalFrame believed_{},proven_{};
    void believe();
    enum class Transport { Prepare, Recover, Relink };
    bool transport(const SignalGrid& old,Transport mode);
    bool preserve(const SignalGrid& old);
    bool overlap();
    void continuity();
    void displacement(const SignalGrid& previous);
    void follow();
    void measure();
    std::optional<DepthSignals> complete(const SignalFrame* next,std::span<const SignalPixel> pixels);
public:
    std::optional<DepthSignals> append(const SignalFrame& info,std::span<const SignalPixel> pixels,
                                       const AureaGrid* detail=nullptr,
                                       SurfaceMemory* memory=nullptr,SurfaceHints* hints=nullptr);
    const std::optional<DepthSignals>& current() const { return pending_; }
    const MotionProof& motion() const { return proof_; }
    bool ready() const { return streak_==required; }
    bool continuous() const { return continuous_ || (rest_.pairs==required && !rest_.unvoted); }
    // Only a strict series can also start the motion request.
    bool request_map(const ProbeTag& tag,uint64_t anchor,SurveyReply reply=SurveyReply::Strict);
    void cancel_motion() { wake_={}; }
    void cancel_request() {
        wake_={};
        rest_.cold.picture=rest_.cold.tick=rest_.cold.strict=rest_.cold.passed=0;
    }
    bool mapped(uint64_t token) const {
        return (wake_.armed || rest_ready() || map_run_==required || regions_.review || regions_.recheck ||
                regions_.isolated || acquisition_.spread() || private_link_ || local_.mask) &&
               token && frames_[last_].info.source.token==token;
    }
    // The physical route, whatever number the survey gives it today.
    bool believes(uint64_t resource,bool reversed) const;
    // Off, only the strict examinations decide. Survives reset().
    void carry(bool on) { carry_=on; }
    std::optional<DepthSignals> flush() { return complete(nullptr,{}); }
    void reset();
};

} // namespace sj3d
