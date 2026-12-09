using UnrealBuildTool;

public class WeirdGPTarget : TargetRules
{
	public WeirdGPTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("WeirdGP");
	}
}
