// A graph edited the way an editor inside the game does it: loaded from the
// compiled asset into a NodeGraphDraft, changed, saved, and handed to a running
// FsmComponent. Here and not in deki-nodegraph because it takes real node
// types: ones with an inside, a list of outputs, a stack of children.
//
// Also the actions of FsmGameActions.cpp that need no picture: Key, Move and
// Next Frame.

#include <gtest/gtest.h>

#include "FsmActionRegistry.h"
#include "FsmActions.h"
#include "FsmComponent.h"
#include "FsmGraph.h"
#include "deki-input/DekiInput.h"
#include "deki-nodegraph/NodeGraphData.h"
#include "deki-nodegraph/NodeGraphDraft.h"
#include "deki-nodegraph/NodeTypeRegistry.h"

#include <deki/Object.h>
#include <deki/Time.h>

#include <string>
#include <vector>

using namespace DekiFsm;
using DekiNodeGraph::DekiNodeMeta;
using DekiNodeGraph::DraftNode;
using DekiNodeGraph::FindNodeProperty;
using DekiNodeGraph::NodeGraphDraft;

namespace
{
uint32_t g_KeyDown = 0;
}

// The keyboard is whatever the test says.
bool DekiInput::DekiInput::IsKeyPressed(uint32_t key)
{
    return key == g_KeyDown;
}

namespace
{

const DekiNodeMeta& Type(const char* name)
{
    for (const DekiNodeMeta* meta : DekiNodeGraph::NodeTypeRegistry::Instance().GetAllNodes())
    {
        if (std::string(meta->name) == name)
        {
            return *meta;
        }
    }
    ADD_FAILURE() << "no node type " << name;
    static const DekiNodeMeta none{};
    return none;
}

uint32_t IdOf(const NodeGraphDraft& draft, const char* name, uint32_t owner = 0)
{
    for (const DraftNode& node : draft.GraphOf(owner)->nodes)
    {
        if (std::string(node.meta->name) == name)
        {
            return node.id;
        }
    }
    return 0;
}

void Set(NodeGraphDraft& draft, uint32_t node, const char* property, const char* value)
{
    DraftNode* found = draft.FindNode(node);
    ASSERT_NE(found, nullptr);
    const Deki::PropertyInfo* p = FindNodeProperty(*found->meta, property);
    ASSERT_NE(p, nullptr) << property;
    EXPECT_TRUE(DekiNodeGraph::SetNodeValueText(found->instance, *p, value)) << property << " = " << value;
}

std::string Get(const NodeGraphDraft& draft, uint32_t node, const char* property)
{
    const DraftNode* found = draft.FindNode(node);
    const Deki::PropertyInfo* p = found ? FindNodeProperty(*found->meta, property) : nullptr;
    return p ? DekiNodeGraph::NodeValueText(found->instance, *p) : "(none)";
}

// Start -> one state, whose actions the test adds.
struct OneState
{
    NodeGraphDraft draft;
    uint32_t state = 0;
    uint32_t entry = 0;
    uint32_t last = 0;

    OneState()
    {
        draft.AddPermanentNodes("Fsm");
        state = draft.AddNode(Type("FsmState"), 100, 50);
        entry = IdOf(draft, "FsmActionEntry", state);
        last = entry;
        EXPECT_TRUE(draft.AddLink({ IdOf(draft, "FsmStart"), 0, state, 0 }));
        // It ends here: nothing waits for its end.
        EXPECT_TRUE(draft.RemoveOutput(state, 0));
    }

    uint32_t Then(const char* type)
    {
        const uint32_t id = draft.AddNode(Type(type), 0, 0, state);
        EXPECT_TRUE(draft.AddLink({ last, 0, id, 0 }));
        last = id;
        return id;
    }
};

class FsmGraphEdit : public ::testing::Test
{
protected:
    static void SetUpTestSuite() { RegisterGameActions(); }

    void SetUp() override
    {
        g_KeyDown = 0;
        object = new Deki::Object("Hero");
        fsm = object->AddComponent<FsmComponent>();
    }
    void TearDown() override { delete object; }

    bool Run(const NodeGraphDraft& draft)
    {
        const std::vector<uint8_t> graph = draft.Save();
        return fsm->RunGraph(graph.data(), graph.size());
    }

    void Frames(int count, float milliseconds = 100.0f)
    {
        for (int i = 0; i < count; ++i)
        {
            Deki::Time::UpdateF(milliseconds);
            fsm->Update();
        }
    }

    Deki::Object* object = nullptr;
    FsmComponent* fsm = nullptr;
};

}  // namespace

// --- The draft ---

TEST_F(FsmGraphEdit, AFreshGraphHasTheFixedPartsOnceEach)
{
    NodeGraphDraft draft;
    draft.AddPermanentNodes("Fsm");
    const size_t count = draft.GraphOf(0)->nodes.size();
    EXPECT_NE(IdOf(draft, "FsmStart"), 0u);
    EXPECT_NE(IdOf(draft, "FsmVariables"), 0u);
    EXPECT_EQ(IdOf(draft, "FsmActionEntry"), 0u) << "a part of a state's inside, not of the graph";
    draft.AddPermanentNodes("Fsm");
    EXPECT_EQ(draft.GraphOf(0)->nodes.size(), count);
    EXPECT_FALSE(draft.RemoveNode(IdOf(draft, "FsmStart")));
}

TEST_F(FsmGraphEdit, SavedAndLoadedItIsTheSameGraph)
{
    OneState one;
    const uint32_t move = one.Then("FsmMove");
    Set(one.draft, one.state, "name", "Walking");
    Set(one.draft, move, "xPerSecond", "-2.5");
    ASSERT_TRUE(one.draft.AddOutput(one.state, "JUMP"));
    const uint32_t variables = IdOf(one.draft, "FsmVariables");
    ASSERT_EQ(one.draft.AddChild(variables, Type("FsmNumberVar")), 0);

    const std::vector<uint8_t> bytes = one.draft.Save();
    NodeGraphDraft again;
    ASSERT_TRUE(again.Load(bytes.data(), bytes.size()));
    EXPECT_EQ(again.Save(), bytes);
    EXPECT_EQ(Get(again, one.state, "name"), "Walking");
    EXPECT_EQ(Get(again, move, "xPerSecond"), "-2.5");
    EXPECT_EQ(again.OwnerOf(move), one.state);
    EXPECT_EQ(NodeGraphDraft::OutputName(*again.FindNode(one.state), 0), "JUMP");
    EXPECT_EQ(again.FindNode(variables)->children.size(), 1u);
    ASSERT_NE(again.LinkFrom(one.entry, 0), nullptr);
    EXPECT_EQ(again.LinkFrom(one.entry, 0)->toNode, move);
    // A new one does not take an id that is in use.
    EXPECT_GT(again.AddNode(Type("FsmState"), 0, 0), move);
}

TEST_F(FsmGraphEdit, JunkIsNoGraph)
{
    OneState one;
    one.Then("FsmMove");
    std::vector<uint8_t> bytes = one.draft.Save();
    NodeGraphDraft draft;
    EXPECT_FALSE(draft.Load(nullptr, 0));
    for (size_t size = 1; size < bytes.size(); size += 7)
    {
        EXPECT_FALSE(draft.Load(bytes.data(), size)) << size << " bytes of " << bytes.size();
        EXPECT_TRUE(draft.GraphOf(0)->nodes.empty());
    }
}

TEST_F(FsmGraphEdit, AnOutputLeadsToOnePlace)
{
    OneState one;
    const uint32_t first = one.Then("FsmMove");
    const uint32_t second = one.draft.AddNode(Type("FsmNextFrame"), 0, 0, one.state);
    ASSERT_TRUE(one.draft.AddLink({ one.entry, 0, second, 0 }));
    EXPECT_EQ(one.draft.LinkFrom(one.entry, 0)->toNode, second);
    EXPECT_EQ(one.draft.GraphOf(one.state)->links.size(), 1u);
    EXPECT_FALSE(one.draft.AddLink({ one.entry, 5, first, 0 })) << "no such output";
    EXPECT_FALSE(one.draft.AddLink({ one.entry, 0, one.state, 0 })) << "that is outside";
}

TEST_F(FsmGraphEdit, RemovingAnOutputKeepsTheOthersWired)
{
    OneState one;
    const uint32_t other = one.draft.AddNode(Type("FsmState"), 0, 0);
    ASSERT_TRUE(one.draft.AddOutput(one.state, "A"));
    ASSERT_TRUE(one.draft.AddOutput(one.state, "B"));
    ASSERT_TRUE(one.draft.AddLink({ one.state, 0, one.state, 0 }));
    ASSERT_TRUE(one.draft.AddLink({ one.state, 1, other, 0 }));
    ASSERT_TRUE(one.draft.RemoveOutput(one.state, 0));
    EXPECT_EQ(NodeGraphDraft::OutputCount(*one.draft.FindNode(one.state)), 1);
    ASSERT_NE(one.draft.LinkFrom(one.state, 0), nullptr);
    EXPECT_EQ(one.draft.LinkFrom(one.state, 0)->toNode, other);
}

TEST_F(FsmGraphEdit, ACopyIsItsOwnInsideToo)
{
    OneState one;
    const uint32_t move = one.Then("FsmMove");
    one.Then("FsmNextFrame");
    const uint32_t copy = one.draft.CopyNode(one.state, 30, 40);
    ASSERT_NE(copy, 0u);
    EXPECT_FLOAT_EQ(one.draft.FindNode(copy)->x, 130.0f);
    const uint32_t copiedMove = IdOf(one.draft, "FsmMove", copy);
    const uint32_t copiedEntry = IdOf(one.draft, "FsmActionEntry", copy);
    EXPECT_NE(copiedMove, move);
    ASSERT_NE(one.draft.LinkFrom(copiedEntry, 0), nullptr);
    EXPECT_EQ(one.draft.LinkFrom(copiedEntry, 0)->toNode, copiedMove);
    ASSERT_NE(one.draft.LinkFrom(copiedMove, 0), nullptr);
    EXPECT_EQ(one.draft.LinkFrom(copiedMove, 0)->toNode, IdOf(one.draft, "FsmNextFrame", copy));

    Set(one.draft, copiedMove, "seconds", "9");
    EXPECT_NE(Get(one.draft, move, "seconds"), "9");
    EXPECT_EQ(one.draft.CopyNode(one.entry, 0, 0), 0u) << "a state has one entry";
}

TEST_F(FsmGraphEdit, ValuesAreTextThatHasToMakeSense)
{
    OneState one;
    const uint32_t key = one.Then("FsmKey");
    Set(one.draft, key, "key", "Left");
    EXPECT_EQ(Get(one.draft, key, "key"), "Left");
    DraftNode* node = one.draft.FindNode(key);
    const Deki::PropertyInfo* p = FindNodeProperty(*node->meta, "key");
    EXPECT_FALSE(DekiNodeGraph::SetNodeValueText(node->instance, *p, "Nothing"));
    EXPECT_EQ(Get(one.draft, key, "key"), "Left");
}

// --- Running it ---

TEST_F(FsmGraphEdit, AChangedGraphRunsFromItsBeginning)
{
    OneState one;
    const uint32_t move = one.Then("FsmMove");
    Set(one.draft, move, "xPerSecond", "1");
    Set(one.draft, move, "yPerSecond", "0");
    Set(one.draft, move, "seconds", "100");
    ASSERT_TRUE(Run(one.draft));
    Frames(10);
    EXPECT_NEAR(object->GetX(), 1.0f, 0.01f);
    EXPECT_TRUE(fsm->IsNodeRunning(one.state));
    EXPECT_TRUE(fsm->IsNodeRunning(move));
    EXPECT_FALSE(fsm->IsNodeRunning(one.entry));

    Set(one.draft, move, "xPerSecond", "-1");
    ASSERT_TRUE(Run(one.draft));
    Frames(10);
    EXPECT_NEAR(object->GetX(), 0.0f, 0.01f);
    EXPECT_EQ(fsm->GraphError(), "");
}

TEST_F(FsmGraphEdit, AGraphThatCannotLoadLeavesTheOldOneRunning)
{
    OneState one;
    const uint32_t move = one.Then("FsmMove");
    Set(one.draft, move, "seconds", "100");
    ASSERT_TRUE(Run(one.draft));
    Frames(1);
    const std::vector<uint8_t> junk = { 1, 2, 3 };
    EXPECT_FALSE(fsm->RunGraph(junk.data(), junk.size()));
    Frames(1);
    EXPECT_TRUE(fsm->IsNodeRunning(move));
}

TEST_F(FsmGraphEdit, WhatStopsItIsTold)
{
    OneState one;
    const uint32_t first = one.Then("FsmKey");
    Set(one.draft, first, "check", "LookNow");
    // Up leads back to itself, with nothing that takes time.
    ASSERT_TRUE(one.draft.AddLink({ first, 1, first, 0 }));
    ASSERT_TRUE(Run(one.draft));
    Frames(1);
    EXPECT_TRUE(fsm->Failed());
    EXPECT_NE(fsm->GraphError(), "");
    // Mended, it runs again.
    one.draft.RemoveLinkFrom(first, 1);
    ASSERT_TRUE(Run(one.draft));
    Frames(1);
    EXPECT_EQ(fsm->GraphError(), "");
}

// --- The actions ---

TEST_F(FsmGraphEdit, KeyWaitsForAPressAndNotForAKeyHeldBefore)
{
    OneState one;
    const uint32_t key = one.Then("FsmKey");
    Set(one.draft, key, "key", "Space");
    ASSERT_TRUE(Run(one.draft));
    g_KeyDown = static_cast<uint32_t>(FsmKey::Space);
    Frames(3);
    EXPECT_TRUE(fsm->IsNodeRunning(key)) << "it was down when the action started";
    g_KeyDown = 0;
    Frames(1);
    EXPECT_TRUE(fsm->IsNodeRunning(key));
    g_KeyDown = static_cast<uint32_t>(FsmKey::Space);
    Frames(1);
    EXPECT_FALSE(fsm->IsNodeRunning(key));
}

TEST_F(FsmGraphEdit, KeyThatIsHeldCountsWhenItMay)
{
    OneState one;
    const uint32_t key = one.Then("FsmKey");
    Set(one.draft, key, "key", "A");
    Set(one.draft, key, "check", "WaitUntilHeld");
    ASSERT_TRUE(Run(one.draft));
    Frames(2);
    EXPECT_TRUE(fsm->IsNodeRunning(key));
    g_KeyDown = 'a';
    Frames(1);
    EXPECT_FALSE(fsm->IsNodeRunning(key));
}

TEST_F(FsmGraphEdit, MoveGoesAsFarAsItsTimeAllows)
{
    OneState one;
    const uint32_t move = one.Then("FsmMove");
    Set(one.draft, move, "xPerSecond", "2");
    Set(one.draft, move, "yPerSecond", "-4");
    Set(one.draft, move, "seconds", "0.25");
    ASSERT_TRUE(Run(one.draft));
    Frames(10);
    EXPECT_NEAR(object->GetX(), 0.5f, 0.001f);
    EXPECT_NEAR(object->GetY(), -1.0f, 0.001f);
}

// The loop a game is made of: look at a key, move for a frame, again.
TEST_F(FsmGraphEdit, ARingThatMovesOneFrameAtATime)
{
    OneState one;
    const uint32_t look = one.Then("FsmKey");
    Set(one.draft, look, "key", "Right");
    Set(one.draft, look, "check", "LookNow");
    const uint32_t move = one.Then("FsmMove");
    Set(one.draft, move, "xPerSecond", "1");
    Set(one.draft, move, "yPerSecond", "0");
    Set(one.draft, move, "seconds", "0");
    const uint32_t wait = one.draft.AddNode(Type("FsmNextFrame"), 0, 0, one.state);
    ASSERT_TRUE(one.draft.AddLink({ move, 0, look, 0 }));
    ASSERT_TRUE(one.draft.AddLink({ look, 1, wait, 0 }));
    ASSERT_TRUE(one.draft.AddLink({ wait, 0, look, 0 }));
    ASSERT_TRUE(Run(one.draft));
    Frames(5);
    EXPECT_FLOAT_EQ(object->GetX(), 0.0f);
    g_KeyDown = static_cast<uint32_t>(FsmKey::Right);
    Frames(10);
    EXPECT_NEAR(object->GetX(), 1.0f, 0.15f);
    EXPECT_EQ(fsm->GraphError(), "");
}
