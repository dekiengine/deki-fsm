// Runtime behavior of the actions a game is played with: a key, two objects
// touching, moving at a speed. FsmActionLibrary.cpp has the rest and explains
// how actions keep their state.

#include "FsmActionRegistry.h"
#include "FsmActions.h"

#include "deki-input/DekiInput.h"
#include "deki-rendering/RendererComponent.h"

#include <deki/Component.h>
#include <deki/Object.h>

#include <algorithm>
#include <cmath>

namespace DekiFsm
{

namespace
{
constexpr int kFirstPin = 0;
constexpr int kSecondPin = 1;

// ---------------------------------------------------------------------------
// Key
// ---------------------------------------------------------------------------

struct KeyState
{
    // Down already when the action started, and not let go since.
    bool stillHeld;
};

bool IsDown(const FsmKeyAction& action)
{
    return DekiInput::DekiInput::IsKeyPressed(static_cast<uint32_t>(action.key));
}

void KeyEnter(const void* data, void* state, FsmContext& /*ctx*/)
{
    static_cast<KeyState*>(state)->stillHeld = IsDown(*static_cast<const FsmKeyAction*>(data));
}

int KeyUpdate(const void* data, void* state, FsmContext& /*ctx*/)
{
    const auto& action = *static_cast<const FsmKeyAction*>(data);
    auto* s = static_cast<KeyState*>(state);
    const bool down = IsDown(action);
    if (action.check == FsmKeyCheck::LookNow)
    {
        return down ? kFirstPin : kSecondPin;
    }
    s->stillHeld = s->stillHeld && down;
    const bool counts = down && (action.check == FsmKeyCheck::WaitUntilHeld || !s->stillHeld);
    return counts ? kFirstPin : kFsmActionRunning;
}

const FsmActionOps kKeyOps = { sizeof(KeyState), &KeyEnter, &KeyUpdate, nullptr };

// ---------------------------------------------------------------------------
// Touching
// ---------------------------------------------------------------------------

struct Box
{
    float left = 0.0f;
    float bottom = 0.0f;
    float right = 0.0f;
    float top = 0.0f;
    bool any = false;
};

// Grows `box` by what `object` and its children draw.
void AddDrawn(Deki::Object& object, Box& box)
{
    if (!object.IsActive())
    {
        return;
    }
    for (const auto* renderer : object.GetComponents<DekiRendering::RendererComponent>())
    {
        float width = 0.0f;
        float height = 0.0f;
        if (!renderer->GetContentExtents(width, height))
        {
            continue;
        }
        const float angle = object.GetWorldRotation();
        const float c = std::fabs(std::cos(angle));
        const float s = std::fabs(std::sin(angle));
        width = std::fabs(width * object.GetWorldScaleX()) / 2.0f;
        height = std::fabs(height * object.GetWorldScaleY()) / 2.0f;
        const float halfW = width * c + height * s;
        const float halfH = width * s + height * c;
        const float x = object.GetWorldX();
        const float y = object.GetWorldY();
        box.left = box.any ? std::min(box.left, x - halfW) : x - halfW;
        box.right = box.any ? std::max(box.right, x + halfW) : x + halfW;
        box.bottom = box.any ? std::min(box.bottom, y - halfH) : y - halfH;
        box.top = box.any ? std::max(box.top, y + halfH) : y + halfH;
        box.any = true;
    }
    for (Deki::Object* child : object.GetChildren())
    {
        AddDrawn(*child, box);
    }
}

// Finds its objects every frame: one may be destroyed while this waits.
int TouchingUpdate(const void* data, void* /*state*/, FsmContext& ctx)
{
    const auto& action = *static_cast<const FsmTouchingAction*>(data);
    Deki::Object* first = ctx.ResolveTarget(action.targetObject);
    Deki::Object* second = first ? ctx.ResolveTarget(action.otherObject) : nullptr;
    if (!second)
    {
        // The machine has failed.
        return kFsmActionRunning;
    }
    Box a;
    Box b;
    if (first->IsActiveInHierarchy() && second->IsActiveInHierarchy())
    {
        AddDrawn(*first, a);
        AddDrawn(*second, b);
    }
    const bool touch = a.any && b.any && a.left < b.right && b.left < a.right && a.bottom < b.top && b.bottom < a.top;
    if (touch)
    {
        return kFirstPin;
    }
    return action.waitUntilTrue ? kFsmActionRunning : kSecondPin;
}

const FsmActionOps kTouchingOps = { 0, nullptr, &TouchingUpdate, nullptr };

// ---------------------------------------------------------------------------
// Move and Next Frame
// ---------------------------------------------------------------------------

struct MoveState
{
    float elapsed;
    bool moved;
};

int MoveUpdate(const void* data, void* state, FsmContext& ctx)
{
    const auto& action = *static_cast<const FsmMoveAction*>(data);
    auto* s = static_cast<MoveState*>(state);
    Deki::Object* object = ctx.ResolveTarget(action.targetObject);
    if (!object)
    {
        return kFsmActionRunning;
    }
    const bool oneFrame = action.seconds <= 0.0f;
    if (oneFrame && s->moved)
    {
        return kFirstPin;
    }
    const float time = oneFrame ? ctx.dt : std::min(ctx.dt, action.seconds - s->elapsed);
    object->SetLocalPosition(object->GetX() + action.xPerSecond * time, object->GetY() + action.yPerSecond * time);
    s->elapsed += time;
    s->moved = true;
    if (oneFrame || s->elapsed < action.seconds)
    {
        return kFsmActionRunning;
    }
    // The rest of the frame goes on down the flow.
    ctx.dt -= time;
    return kFirstPin;
}

const FsmActionOps kMoveOps = { sizeof(MoveState), nullptr, &MoveUpdate, nullptr };

struct NextFrameState
{
    bool waited;
};

int NextFrameUpdate(const void* /*data*/, void* state, FsmContext& /*ctx*/)
{
    auto* s = static_cast<NextFrameState*>(state);
    if (s->waited)
    {
        return kFirstPin;
    }
    s->waited = true;
    return kFsmActionRunning;
}

const FsmActionOps kNextFrameOps = { sizeof(NextFrameState), nullptr, &NextFrameUpdate, nullptr };

template <typename Action>
void AddGameAction(const FsmActionOps& ops)
{
    FsmActionRegistry::Instance().Register(::Deki::HashString(Action::StaticNodeName), ops);
}
}  // namespace

void RegisterGameActions()
{
    AddGameAction<FsmKeyAction>(kKeyOps);
    AddGameAction<FsmTouchingAction>(kTouchingOps);
    AddGameAction<FsmMoveAction>(kMoveOps);
    AddGameAction<FsmNextFrameAction>(kNextFrameOps);
}

}  // namespace DekiFsm
