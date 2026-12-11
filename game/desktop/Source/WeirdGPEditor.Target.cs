using UnrealBuildTool;

public class WeirdGPEditorTarget : TargetRules
{
	public WeirdGPEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("WeirdGP");
	}
}
