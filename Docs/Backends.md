# Choosing a DreamTree backend

Enable DreamStateTree in the project and use UE 5.8. No DreamTree runtime is required by the generated
assets. Keep the runtime modules that define any custom UE tasks, decorators and services.

## One source, two outputs

The same body works with either backend. Sequence advances on success. Selector tries the next child
on failure. A stopped branch exits without running its remaining tasks.

~~~dtr
Tree(Name="AI/Patrol", Backend=StateTree)
{
    Selector Root {
        Sequence Patrol {
            do Wait(0.3)
            do Wait(Duration = 0.5)
        }
        do Wait(1)
    }
}
~~~

The header selects the normal output. To compare implementations without changing that asset, use a
single portable file and the backend switch. These commands run in the existing test host by default.

~~~powershell
$source = (Resolve-Path -LiteralPath 'Examples/DualBackend/SharedST.dtr').Path
./Tools/dtree.ps1 build -File $source -Backend StateTree
./Tools/dtree.ps1 build -File $source -Backend BehaviorTree
~~~

The switch appends _ST or _BT to the declared name. Removing the switch uses the declared name unchanged.
For a game pass -Project explicitly. Changing the header alone cannot turn an existing StateTree into
a Behavior Tree at the same asset path. Give different asset classes distinct names.

- The common subset is named Sequence and Selector composites and compatible leaf tasks. Wait is Delay
  on StateTree and Wait on BehaviorTree. Native task arguments are checked by the selected backend.
  Project tasks require compatible native implementations on both sides. Equal names do not imply
  equal execution semantics. The two UE schedulers can use different numbers of ticks.
- StateTree defaults to the Component schema. Supported paths have at most eight active states including
  the leaf. Use the existing [StateTree language](Language.md) for events, arbitrary transitions, property
  functions, utility or simultaneous tasks.
- The StateTree backend rejects decorators and services. A backend switch cannot drop a blackboard or
  a non-default StateTree schema. Backend-specific documents do not accept overrides.

## Native AI content

[BB_Senses](../Examples/DualBackend/BB_Senses.dtr) declares an Actor key and a Bool. Its
[child blackboard](../Examples/DualBackend/BB_Combat.dtr) adds a Float and a Vector. A parent uses
Parent="BB_Senses". A short board name resolves beside the declaring asset. A relative path with a slash
starts at /Game. An absolute package or object path preserves the mount.

~~~dtr
Blackboard(Name="AI/BB_Agent")
{
    Actor Target;
    Float Radius;
    Synced Bool Disabled [Category="Status", Description="Pause this agent"];
}
~~~

Other keys include Int, String, Name, Vector, Rotator, Object, Class, Enum and Struct. Use a quoted type
path for a specific class, enum or struct, for example Object("/Script/Engine.Pawn") TargetPawn;.
The engine can add SelfActor on a root board. The native exporter can include this key.

~~~dtr
BehaviorTree(Name="AI/BT_Agent", Blackboard=BB_Agent)
{
    Sequence Chase {
        service DefaultFocus(Key = Target)
        do MoveTo(Key = Target, AcceptableRadius = BB.Radius) {
            decorator Blackboard(Key = Disabled, BasicOperation = NotSet)
        }
        do Wait(0.2)
    }
}
~~~

Use loaded native subclasses of UBTTaskNode, UBTDecorator and UBTService. Short names omit the
BTTask_, BTDecorator_ or BTService_ prefix. Key selects a blackboard entry. BB.Radius binds a compatible
value-or-blackboard-key property. The backend checks key types, validates a preview and builds the UE
editor graph in child execution order. It supports flat decorators. Blueprint-only node classes, RunBehavior
subtree injection, compound decorator expressions, custom composites and custom blackboard key classes
are outside this version's supported set.

For mixed execution use [BT_Hybrid](../Examples/DualBackend/BT_Hybrid.dtr). RunStateTree starts a
[StateTree with AIComponent schema](../Examples/DualBackend/ST_Observe.dtr) on the behavior tree's AI
controller. Child completion and parent cancellation are covered by the hybrid test.

## Check, build, inspect

~~~powershell
$root = (Resolve-Path -LiteralPath 'Examples/DualBackend').Path
./Tools/dtree.ps1 check -Root $root
./Tools/dtree.ps1 fmt -Root $root -Verify
./Tools/dtree.ps1 build -Root $root
./Tools/dtree.ps1 decompile -Under /Game/DreamTreeExamples -Stdout
~~~

Use a batch for a first build. Checks can use same-batch blackboard previews and StateTree models
before packages exist. A single-file build needs its referenced assets already available. Duplicate
output owners and dependency cycles are diagnosed. Independent documents may still build.

Saving a source can rebuild its asset. For Behavior Trees and Blackboards the Content Browser offers
open, rebuild and explicit export. Export writes the native document. Keep a copy of handwritten
portable sources before replacing them. Native graph layout and source comments do not round-trip
through native export. Automatic fine-grained editor write-back remains specific to native StateTree
documents; synthetic states of a portable tree are never written back as authored states.

## Regression checks

Run Tools/dtree.ps1 test -Preset All in the isolated host. The filters DreamStateTree.Behavior.Dual.,
DreamStateTree.Lang.Portable., DreamStateTree.Compiler.Portable. and DreamStateTree.Compiler.Blackboard
select the new suites. The automation namespace, plugin ID, module names and legacy Tools/dst.ps1
entry point remain stable.
