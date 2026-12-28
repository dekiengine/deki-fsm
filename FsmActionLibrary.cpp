// Runtime behavior (FsmActionOps) for the package's own actions.
//
// The data structs live in FsmActions.h; this file gives each one its
// callbacks and registers them by node-name hash. Per-run state goes in the
// interpreter's zeroed block (ops.stateSize), never in the data struct, which
// every FsmComponent running the same graph asset shares.
//
// Lookups happen in onEnter, never per frame: objects, field bindings and
// literal parsing all land in the state block when the action starts, so
// onUpdate is a store, a compare or a bool read. Nothing here touches a string
// once a state is running.
//
// Anything that cannot be resolved (an object name, a missing component or
// field, a value that does not parse) calls ctx.Fail once, and the machine
// stops.

#include "FsmActions.h"
#include "FsmActionRegistry.h"
#include "FsmComponent.h"

#include "deki-2d/AnimationComponent.h"
#include "deki-2d/ButtonComponent.h"
#include "deki-tween/Easing.h"

#include <deki/Component.h>  // DekiHashString
#include <deki/Object.h>
#include <deki/LogSystem.h>
#include <deki/Scene.h>                   // Instantiate / RemoveObject
#include <deki/reflection/PropertyRef.h>  // BindPropertyRef / Write / Compare

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace DekiFsm
{

namespace
{

// The pin a single-outcome action finishes on. Branching actions name their
// own (Compare Property: kTruePin / kFalsePin), matching the order of the
// labels in their DEKI_NODE_OUTPUTS declaration.
constexpr int kDone = 0;
constexpr int kTruePin = 0;
constexpr int kFalsePin = 1;

// ---------------------------------------------------------------------------
// Binding shared by Set Property and Compare Property.
//
// Both actions resolve their PropertyRef once, in onEnter, into the per-run
// state block: object, component and field lookup and the literal parse all
// happen there, and each frame is a write or a compare through a cached
// pointer. The block is zeroed, not constructed, so BoundState must stay POD.
// ---------------------------------------------------------------------------

struct BoundState
{
    Deki::PropertyBinding binding;
    uint8_t bound;       // 1 once the reference resolved (0: the FSM has failed)
    uint8_t flag;        // Set Property: applied; Compare Property: fired
    uint8_t writesText;  // Set Property: a variable into a text
};

// Resolves a reference to a live binding. A "Variable" reference is the
// machine's own storage, which the engine cannot see; anything else is a
// component field or the object's transform.
bool BindRef(FsmContext& ctx, const Deki::PropertyRef& ref, const char* actionName, Deki::PropertyBinding& out)
{
    if (ref.component == Deki::kVariableRefComponent)
    {
        return ctx.fsm && ctx.fsm->BindVariable(ref, out);
    }

    Deki::Object* target = ctx.ResolveTarget(ref.object);
    if (!target)
    {
        return false;  // ResolveTarget has failed the FSM
    }

    const char* why = nullptr;
    if (!BindPropertyRef(target, ref, out, &why))
    {
        char buf[224];
        std::snprintf(buf, sizeof(buf), "%s: %s (object '%s', component '%s', field '%s')", actionName,
                      why ? why : "unresolved reference", target->GetName().c_str(), ref.component.c_str(),
                      ref.field.c_str());
        ctx.Fail(buf);
        return false;
    }
    return true;
}

// Resolves `ref` and parses `literal` into s->binding. On any miss, fails the
// FSM once, naming what was missing, and leaves s->bound at 0.
void BindOrFail(FsmContext& ctx, const Deki::PropertyRef& ref, const std::string& literal, const char* actionName,
                BoundState* s)
{
    if (!BindRef(ctx, ref, actionName, s->binding))
    {
        return;
    }

    if (!ParsePropertyLiteral(*s->binding.info, literal.c_str(), s->binding.number))
    {
        char buf[224];
        std::snprintf(buf, sizeof(buf), "%s: '%s' is not a valid value for field '%s'", actionName, literal.c_str(),
                      ref.field.c_str());
        ctx.Fail(buf);
        return;
    }
    s->bound = 1;
}

// A number an action takes from a graph variable instead of its literal (its
// "...Variable" field, see FsmActions.h). Read once, as the action starts.
// Returns false, after failing the FSM, when there is no such variable or it
// is not a number.
bool ReadNumberVariable(FsmContext& ctx, const std::string& name, const char* actionName, double& out)
{
    Deki::PropertyRef ref;
    ref.component = Deki::kVariableRefComponent;
    ref.field = name;
    ref.Rehash();
    Deki::PropertyBinding b;
    if (!ctx.fsm || !ctx.fsm->BindVariable(ref, b))
    {
        return false;  // the FSM has failed, naming the variable
    }
    if (static_cast<Deki::PropertyType>(b.info->type) == Deki::PropertyType::String)
    {
        char buf[192];
        std::snprintf(buf, sizeof(buf), "%s: variable '%s' is text, and this takes a number", actionName, name.c_str());
        ctx.Fail(buf);
        return false;
    }
    out = ReadBoundProperty(b);
    return true;
}

// BindOrFail, with the operand taken from `variable` when one is named.
void BindOrFailFrom(FsmContext& ctx, const Deki::PropertyRef& ref, const std::string& literal,
                    const std::string& variable, const char* actionName, BoundState* s)
{
    if (variable.empty())
    {
        BindOrFail(ctx, ref, literal, actionName, s);
        return;
    }
    if (!BindRef(ctx, ref, actionName, s->binding))
    {
        return;
    }
    const auto type = static_cast<Deki::PropertyType>(s->binding.info->type);
    if (type == Deki::PropertyType::String || type == Deki::PropertyType::Vector2)
    {
        char buf[224];
        std::snprintf(buf, sizeof(buf), "%s: a variable gives one number, and field '%s' is not a number", actionName,
                      ref.field.c_str());
        ctx.Fail(buf);
        return;
    }
    if (!ReadNumberVariable(ctx, variable, actionName, s->binding.number))
    {
        return;
    }
    s->bound = 1;
}

// ---------------------------------------------------------------------------
// Wait
// ---------------------------------------------------------------------------

struct WaitState
{
    float elapsed;
    float seconds;
};

void WaitEnter(const void* data, void* state, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmWaitAction*>(data);
    auto* s = static_cast<WaitState*>(state);
    s->seconds = d->seconds;
    if (!d->secondsVariable.empty())
    {
        double seconds = 0.0;
        if (ReadNumberVariable(ctx, d->secondsVariable, "Wait", seconds))
        {
            s->seconds = static_cast<float>(seconds);
        }
    }
}

int WaitUpdate([[maybe_unused]] const void* data, void* state, FsmContext& ctx)
{
    auto* s = static_cast<WaitState*>(state);
    s->elapsed += ctx.dt;
    if (s->elapsed < s->seconds)
    {
        return kFsmActionRunning;
    }
    ctx.dt = s->elapsed - s->seconds;  // the rest of the frame goes on down the flow
    return kDone;
}

const FsmActionOps kWaitOps = { sizeof(WaitState), &WaitEnter, &WaitUpdate, nullptr };

// ---------------------------------------------------------------------------
// Send Event
// ---------------------------------------------------------------------------

struct SendEventState
{
    float elapsed;
    uint8_t sent;
};

int SendEventUpdate(const void* data, void* state, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmSendEventAction*>(data);
    auto* s = static_cast<SendEventState*>(state);
    if (s->sent)
    {
        return kDone;
    }
    if (d->eventName.empty())
    {
        ctx.Fail("Send Event action has an empty event name");
        return kDone;
    }
    s->elapsed += ctx.dt;
    if (s->elapsed >= d->delaySec)
    {
        ctx.dt = s->elapsed - d->delaySec;
        ctx.SendEvent(d->eventName);
        s->sent = 1;
        return kDone;
    }
    return kFsmActionRunning;
}

const FsmActionOps kSendEventOps = { sizeof(SendEventState), nullptr, &SendEventUpdate, nullptr };

// ---------------------------------------------------------------------------
// Set Property
// ---------------------------------------------------------------------------

// A variable's value as text, "3" for 3.0. False, after failing the FSM, when
// there is no such variable.
bool ReadVariableText(FsmContext& ctx, const std::string& name, std::string& out)
{
    Deki::PropertyRef ref;
    ref.component = Deki::kVariableRefComponent;
    ref.field = name;
    ref.Rehash();
    Deki::PropertyBinding b;
    if (!ctx.fsm || !ctx.fsm->BindVariable(ref, b))
    {
        return false;
    }
    const auto type = static_cast<Deki::PropertyType>(b.info->type);
    if (type == Deki::PropertyType::String)
    {
        out = *static_cast<const std::string*>(b.field);
        return true;
    }
    char text[40];
    std::snprintf(text, sizeof(text), "%.6g", ReadBoundProperty(b));
    out = type != Deki::PropertyType::Bool ? text : ReadBoundProperty(b) != 0.0 ? "true" : "false";
    return true;
}

void SetPropertyEnter(const void* data, void* state, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmSetPropertyAction*>(data);
    auto* s = static_cast<BoundState*>(state);
    if (!d->valueVariable.empty() && BindRef(ctx, d->target, "Set Property", s->binding) &&
        static_cast<Deki::PropertyType>(s->binding.info->type) == Deki::PropertyType::String)
    {
        s->writesText = 1;
        s->bound = 1;
        return;
    }
    if (ctx.fsm && ctx.fsm->Failed())
    {
        return;
    }
    BindOrFailFrom(ctx, d->target, d->value, d->valueVariable, "Set Property", static_cast<BoundState*>(state));
}

int SetPropertyUpdate(const void* data, void* state, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmSetPropertyAction*>(data);
    auto* s = static_cast<BoundState*>(state);
    if (!s->bound)
    {
        return kDone;  // the FSM failed in onEnter
    }

    // Everything costly happened at bind time, so this is a store. A value
    // read from a variable is a number, not text to parse.
    if (s->writesText)
    {
        // The value in front of the variable's: "Score: " and 3.
        std::string text;
        if (ReadVariableText(ctx, d->valueVariable, text))
        {
            WriteBoundProperty(s->binding, d->value + text);
        }
    }
    else if (d->valueVariable.empty())
    {
        WriteBoundProperty(s->binding, d->value);
    }
    else
    {
        WriteBoundNumbers(s->binding, s->binding.number, s->binding.number2);
    }
    s->flag = 1;
    return d->everyFrame ? kFsmActionRunning : kDone;  // everyFrame keeps the flow here
}

const FsmActionOps kSetPropertyOps = { sizeof(BoundState), &SetPropertyEnter, &SetPropertyUpdate, nullptr };

// ---------------------------------------------------------------------------
// Compare Property
// ---------------------------------------------------------------------------

void CompareEnter(const void* data, void* state, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmComparePropertyAction*>(data);
    auto* s = static_cast<BoundState*>(state);
    BindOrFail(ctx, d->target, d->value, "Compare Property", s);
    if (!s->bound)
    {
        return;
    }

    // Less/greater on a string means nothing here; fail at bind time rather
    // than compare something surprising every frame.
    if (static_cast<Deki::PropertyType>(s->binding.info->type) == Deki::PropertyType::String &&
        d->compare != FsmCompareOp::Equals && d->compare != FsmCompareOp::NotEquals)
    {
        ctx.Fail("Compare Property: Less/Greater on a String field");
        s->bound = 0;
    }
}

int CompareUpdate(const void* data, void* state, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmComparePropertyAction*>(data);
    auto* s = static_cast<BoundState*>(state);
    if (!s->bound)
    {
        return kDone;  // the FSM failed in onEnter
    }

    const int cmp = CompareBoundProperty(s->binding, d->value);
    bool holds = false;
    switch (d->compare)
    {
        case FsmCompareOp::Equals: holds = cmp == 0; break;
        case FsmCompareOp::NotEquals: holds = cmp != 0; break;
        case FsmCompareOp::Less: holds = cmp < 0; break;
        case FsmCompareOp::Greater: holds = cmp > 0; break;
    }

    // Gate: wait here, testing every frame, until the comparison holds, then
    // leave down "true". This mode has no false outcome.
    if (d->waitUntilTrue)
    {
        return holds ? kTruePin : kFsmActionRunning;
    }

    // Branch: decide now and leave down the matching pin. The outcome is the
    // wire that gets followed; no event names are needed.
    return holds ? kTruePin : kFalsePin;
}

const FsmActionOps kCompareOps = { sizeof(BoundState), &CompareEnter, &CompareUpdate, nullptr };

// ---------------------------------------------------------------------------
// Tween Property
// ---------------------------------------------------------------------------

// Bound once in onEnter, with the start values read from the live field.
// A Vector2 target drives both axes, so one action can move diagonally.
struct TweenState
{
    Deki::PropertyBinding binding;
    uint8_t bound;
    float elapsed;
    float duration;  // `duration`, or durationVariable's value at the start
    double start;    // first axis
    double start2;   // second axis (Vector2 targets)
};

void TweenEnter(const void* data, void* state, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmTweenPropertyAction*>(data);
    auto* s = static_cast<TweenState*>(state);

    if (!BindRef(ctx, d->target, "Tween Property", s->binding))
    {
        return;  // the FSM has failed
    }

    const auto type = static_cast<Deki::PropertyType>(s->binding.info->type);
    if (type != Deki::PropertyType::Float && type != Deki::PropertyType::Double && type != Deki::PropertyType::Vector2)
    {
        ctx.Fail("Tween Property: only float and Vector2 fields can be tweened");
        return;
    }

    if (!d->toVariable.empty())
    {
        if (type == Deki::PropertyType::Vector2)
        {
            ctx.Fail("Tween Property: toVariable gives one number, and a Vector2 field needs two");
            return;
        }
        if (!ReadNumberVariable(ctx, d->toVariable, "Tween Property", s->binding.number))
        {
            return;
        }
    }
    else if (!ParsePropertyLiteral(*s->binding.info, d->to.c_str(), s->binding.number, s->binding.number2))
    {
        char buf[224];
        std::snprintf(buf, sizeof(buf), "Tween Property: '%s' is not a valid value for field '%s'", d->to.c_str(),
                      d->target.field.c_str());
        ctx.Fail(buf);
        return;
    }

    s->duration = d->duration;
    if (!d->durationVariable.empty())
    {
        double duration = 0.0;
        if (!ReadNumberVariable(ctx, d->durationVariable, "Tween Property", duration))
        {
            return;
        }
        s->duration = static_cast<float>(duration);
    }

    s->start = ReadBoundProperty(s->binding);
    s->start2 = ReadBoundProperty2(s->binding);
    s->bound = 1;
}

int TweenUpdate(const void* data, void* state, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmTweenPropertyAction*>(data);
    auto* s = static_cast<TweenState*>(state);
    if (!s->bound)
    {
        return kDone;  // the FSM failed in onEnter
    }

    const double end = d->relative ? s->start + s->binding.number : s->binding.number;
    const double end2 = d->relative ? s->start2 + s->binding.number2 : s->binding.number2;

    s->elapsed += ctx.dt;
    float u = s->duration > 0.0f ? s->elapsed / s->duration : 1.0f;
    if (u > 1.0f)
    {
        u = 1.0f;
    }
    const float e = DekiTween::Ease::GetFunction(d->ease)(u);

    WriteBoundNumbers(s->binding, s->start + (end - s->start) * e, s->start2 + (end2 - s->start2) * e);
    if (u < 1.0f)
    {
        return kFsmActionRunning;
    }
    if (s->duration > 0.0f)
    {
        ctx.dt = s->elapsed - s->duration;
    }
    return kDone;
}

const FsmActionOps kTweenOps = { sizeof(TweenState), &TweenEnter, &TweenUpdate, nullptr };

// ---------------------------------------------------------------------------
// Modify Property (arithmetic on any numeric target)
// ---------------------------------------------------------------------------

void ModifyEnter(const void* data, void* state, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmModifyPropertyAction*>(data);
    auto* s = static_cast<BoundState*>(state);
    BindOrFailFrom(ctx, d->target, d->operand, d->operandVariable, "Modify Property", s);
    if (!s->bound)
    {
        return;
    }

    if (static_cast<Deki::PropertyType>(s->binding.info->type) == Deki::PropertyType::String)
    {
        ctx.Fail("Modify Property: arithmetic on a String field");
        s->bound = 0;
    }
}

int ModifyUpdate(const void* data, void* state, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmModifyPropertyAction*>(data);
    auto* s = static_cast<BoundState*>(state);
    if (!s->bound)
    {
        return kDone;  // the FSM failed in onEnter
    }

    const double cur = ReadBoundProperty(s->binding);
    const double rhs = s->binding.number;
    double next = cur;
    switch (d->operation)
    {
        case FsmMathOp::Add: next = cur + rhs; break;
        case FsmMathOp::Subtract: next = cur - rhs; break;
        case FsmMathOp::Multiply: next = cur * rhs; break;
        case FsmMathOp::Divide:
            if (rhs == 0.0)
            {
                ctx.Fail("Modify Property: divide by zero");
                return kDone;
            }
            next = cur / rhs;
            break;
        case FsmMathOp::Min: next = cur < rhs ? cur : rhs; break;
        case FsmMathOp::Max: next = cur > rhs ? cur : rhs; break;
    }

    // Vector2 targets apply the same operation to both axes.
    double next2 = 0.0;
    if (static_cast<Deki::PropertyType>(s->binding.info->type) == Deki::PropertyType::Vector2)
    {
        const double cur2 = ReadBoundProperty2(s->binding);
        const double rhs2 = s->binding.number2;
        switch (d->operation)
        {
            case FsmMathOp::Add: next2 = cur2 + rhs2; break;
            case FsmMathOp::Subtract: next2 = cur2 - rhs2; break;
            case FsmMathOp::Multiply: next2 = cur2 * rhs2; break;
            case FsmMathOp::Divide:
                if (rhs2 == 0.0)
                {
                    ctx.Fail("Modify Property: divide by zero");
                    return kDone;
                }
                next2 = cur2 / rhs2;
                break;
            case FsmMathOp::Min: next2 = cur2 < rhs2 ? cur2 : rhs2; break;
            case FsmMathOp::Max: next2 = cur2 > rhs2 ? cur2 : rhs2; break;
        }
    }

    WriteBoundNumbers(s->binding, next, next2);
    return d->everyFrame ? kFsmActionRunning : kDone;
}

const FsmActionOps kModifyOps = { sizeof(BoundState), &ModifyEnter, &ModifyUpdate, nullptr };

// ---------------------------------------------------------------------------
// Random Property
// ---------------------------------------------------------------------------

void RandomEnter(const void* data, void* state, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmRandomPropertyAction*>(data);
    auto* s = static_cast<BoundState*>(state);
    // No literal to parse: the value comes from the range, not from text.
    if (!BindRef(ctx, d->target, "Random Property", s->binding))
    {
        return;  // the FSM has failed
    }

    if (static_cast<Deki::PropertyType>(s->binding.info->type) == Deki::PropertyType::String)
    {
        ctx.Fail("Random Property: cannot write a random number into a String field");
        return;
    }
    s->bound = 1;
}

int RandomUpdate(const void* data, void* state, FsmContext& /*ctx*/)
{
    const auto* d = static_cast<const FsmRandomPropertyAction*>(data);
    auto* s = static_cast<BoundState*>(state);
    if (!s->bound)
    {
        return kDone;
    }

    auto roll = [&]()
    {
        const double u = static_cast<double>(std::rand()) / (static_cast<double>(RAND_MAX) + 1.0);
        double v = d->min + u * (static_cast<double>(d->max) - static_cast<double>(d->min));
        if (d->wholeNumbers)
        {
            // Inclusive of both ends for whole numbers, which is what "1 to 5"
            // means to someone authoring a die roll.
            const double lo = d->min < d->max ? d->min : d->max;
            const double hi = d->min < d->max ? d->max : d->min;
            v = lo + std::floor(u * (hi - lo + 1.0));
            if (v > hi)
            {
                v = hi;
            }
        }
        return v;
    };

    const bool isVec2 = static_cast<Deki::PropertyType>(s->binding.info->type) == Deki::PropertyType::Vector2;
    WriteBoundNumbers(s->binding, roll(), isVec2 ? roll() : 0.0);
    return kDone;
}

const FsmActionOps kRandomOps = { sizeof(BoundState), &RandomEnter, &RandomUpdate, nullptr };

// ---------------------------------------------------------------------------
// Spawn Scene
// ---------------------------------------------------------------------------

int SpawnUpdate(const void* data, void* /*state*/, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmSpawnSceneAction*>(data);

    Deki::Scene* source = const_cast<Deki::AssetRef<Deki::Scene>&>(d->scene).Get();
    if (!source)
    {
        ctx.Fail("Spawn Scene: no scene assigned (or it failed to load)");
        return kDone;
    }

    Deki::Object* owner = ctx.owner;
    Deki::Scene* into = owner ? owner->GetOwnerScene() : nullptr;
    if (!into)
    {
        ctx.Fail("Spawn Scene: the FSM's object is not in a running scene");
        return kDone;
    }

    float px = d->x;
    float py = d->y;
    if (d->relative && owner)
    {
        px += owner->GetX();
        py += owner->GetY();
    }

    Deki::Object* spawned = source->Instantiate(into, px, py);
    if (!spawned)
    {
        ctx.Fail("Spawn Scene: instantiate failed");
        return kDone;
    }
    if (!d->spawnedName.empty())
    {
        spawned->SetName(d->spawnedName);
    }
    return kDone;
}

const FsmActionOps kSpawnOps = { 0, nullptr, &SpawnUpdate, nullptr };

// ---------------------------------------------------------------------------
// Destroy Object
// ---------------------------------------------------------------------------

int DestroyUpdate(const void* data, void* /*state*/, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmDestroyObjectAction*>(data);

    Deki::Object* target = ctx.ResolveTarget(d->targetObject);
    if (!target)
    {
        return kDone;  // the FSM has failed
    }

    Deki::Scene* owner = target->GetOwnerScene();
    if (!owner)
    {
        ctx.Fail("Destroy Object: the target is not in a running scene");
        return kDone;
    }
    owner->RemoveObject(target);
    return kDone;
}

const FsmActionOps kDestroyOps = { 0, nullptr, &DestroyUpdate, nullptr };

// ---------------------------------------------------------------------------
// Set Parent
// ---------------------------------------------------------------------------

int SetParentUpdate(const void* data, void* /*state*/, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmSetParentAction*>(data);

    Deki::Object* target = ctx.ResolveTarget(d->targetObject);
    if (!target)
    {
        return kDone;  // the FSM has failed
    }

    // An empty new parent means the scene root, so it is resolved separately
    // from ResolveTarget (where empty means "the FSM's own object").
    Deki::Object* parent = nullptr;
    if (!d->newParent.empty())
    {
        parent = ctx.ResolveTarget(d->newParent);
        if (!parent)
        {
            return kDone;  // the FSM has failed
        }
    }
    target->SetParent(parent);
    return kDone;
}

const FsmActionOps kSetParentOps = { 0, nullptr, &SetParentUpdate, nullptr };

// ---------------------------------------------------------------------------
// Play Animation
// ---------------------------------------------------------------------------

struct PlayAnimState
{
    Deki2D::AnimationComponent* anim;
};

void PlayAnimEnter(const void* data, void* state, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmPlayAnimationAction*>(data);
    auto* s = static_cast<PlayAnimState*>(state);

    Deki::Object* target = ctx.ResolveTarget(d->targetObject);
    if (!target)
    {
        return;  // the FSM has failed
    }

    Deki2D::AnimationComponent* anim = target->GetComponent<Deki2D::AnimationComponent>();
    if (!anim)
    {
        char buf[192];
        std::snprintf(buf, sizeof(buf), "Play Animation: object '%s' has no Deki2D::AnimationComponent",
                      target->GetName().c_str());
        ctx.Fail(buf);
        return;
    }

    anim->currentSequence = d->sequence;
    anim->playOnceOverride = !d->loop;
    anim->hasFinished = false;
    anim->Play(/*restart_if_playing*/ true);
    s->anim = anim;
}

int PlayAnimUpdate(const void* data, void* state, FsmContext& /*ctx*/)
{
    const auto* d = static_cast<const FsmPlayAnimationAction*>(data);
    auto* s = static_cast<PlayAnimState*>(state);
    if (!s->anim)
    {
        return kDone;  // the FSM failed in onEnter
    }
    if (!d->waitForFinish)
    {
        return kDone;  // fire and forget: the animation keeps running
    }
    return (s->anim->hasFinished || !s->anim->isPlaying) ? kDone : kFsmActionRunning;
}

const FsmActionOps kPlayAnimOps = { sizeof(PlayAnimState), &PlayAnimEnter, &PlayAnimUpdate, nullptr };

// ---------------------------------------------------------------------------
// Send Event To
// ---------------------------------------------------------------------------

int SendEventToUpdate(const void* data, void* /*state*/, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmSendEventToAction*>(data);

    if (d->eventName.empty())
    {
        ctx.Fail("Send Event To action has an empty event name");
        return kDone;
    }

    Deki::Object* target = ctx.ResolveTarget(d->targetObject);
    if (!target)
    {
        return kDone;  // the FSM has failed
    }

    FsmComponent* fsm = target->GetComponent<FsmComponent>();
    if (!fsm)
    {
        char buf[192];
        std::snprintf(buf, sizeof(buf), "Send Event To: object '%s' has no FsmComponent", target->GetName().c_str());
        ctx.Fail(buf);
        return kDone;
    }
    fsm->SendEvent(d->eventName);
    return kDone;
}

const FsmActionOps kSendEventToOps = { 0, nullptr, &SendEventToUpdate, nullptr };

// ---------------------------------------------------------------------------
// Log
// ---------------------------------------------------------------------------

int LogUpdate(const void* data, void* /*state*/, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmLogAction*>(data);
    DEKI_LOG_INFO("FSM (%s): %s", ctx.owner ? ctx.owner->GetName().c_str() : "?", d->message.c_str());
    return kDone;
}

const FsmActionOps kLogOps = { 0, nullptr, &LogUpdate, nullptr };

// ---------------------------------------------------------------------------
// Watch Button
// ---------------------------------------------------------------------------

// The FsmComponent's watch list owns the clicked flag for the component's
// whole life (it is never erased), so keeping the raw pointer here is safe and
// makes each frame a single bool read.
struct WatchButtonState
{
    bool* clicked;
};

void WatchButtonEnter(const void* data, void* state, FsmContext& ctx)
{
    const auto* d = static_cast<const FsmWatchButtonAction*>(data);
    auto* s = static_cast<WatchButtonState*>(state);

    Deki::Object* target = ctx.ResolveTarget(d->buttonObject);
    if (!target)
    {
        return;  // the FSM has failed
    }

    Deki2D::ButtonComponent* button = target->GetComponent<Deki2D::ButtonComponent>();
    if (!button)
    {
        char buf[192];
        std::snprintf(buf, sizeof(buf), "Watch Button: object '%s' has no Deki2D::ButtonComponent",
                      target->GetName().c_str());
        ctx.Fail(buf);
        return;
    }

    // Registered once per FSM and action instance, so entering the state again
    // does not subscribe to clicks twice.
    s->clicked = ctx.fsm->EnsureClickWatch(data, button).get();
}

int WatchButtonUpdate(const void* /*data*/, void* state, FsmContext& /*ctx*/)
{
    auto* s = static_cast<WatchButtonState*>(state);
    if (!s->clicked)
    {
        return kDone;  // the FSM failed in onEnter
    }

    if (*s->clicked)
    {
        *s->clicked = false;
        return kDone;  // leave down "clicked"
    }
    return kFsmActionRunning;  // keeps watching while the state is active
}

const FsmActionOps kWatchButtonOps = { sizeof(WatchButtonState), &WatchButtonEnter, &WatchButtonUpdate, nullptr };

}  // namespace

// ---------------------------------------------------------------------------
// Registration (typeId = hash of the node name, as the graph loader stores it)
//
// Must be called from DekiFsmInitSystem, not done by REGISTER_FSM_ACTION
// statics: a firmware links the game from an archive, and the linker drops an
// object nothing references, registrars and all, leaving every action without
// runtime ops on the device.
// ---------------------------------------------------------------------------

namespace
{
template <typename Action>
void Add(const FsmActionOps& ops)
{
    FsmActionRegistry::Instance().Register(::Deki::HashString(Action::StaticNodeName), ops);
}
}  // namespace

void RegisterActionLibrary()
{
    Add<FsmWaitAction>(kWaitOps);
    Add<FsmSendEventAction>(kSendEventOps);
    Add<FsmSetPropertyAction>(kSetPropertyOps);
    Add<FsmComparePropertyAction>(kCompareOps);
    Add<FsmModifyPropertyAction>(kModifyOps);
    Add<FsmRandomPropertyAction>(kRandomOps);
    Add<FsmTweenPropertyAction>(kTweenOps);
    Add<FsmSpawnSceneAction>(kSpawnOps);
    Add<FsmDestroyObjectAction>(kDestroyOps);
    Add<FsmSetParentAction>(kSetParentOps);
    Add<FsmPlayAnimationAction>(kPlayAnimOps);
    Add<FsmSendEventToAction>(kSendEventToOps);
    Add<FsmLogAction>(kLogOps);
    Add<FsmWatchButtonAction>(kWatchButtonOps);
}

}  // namespace DekiFsm
