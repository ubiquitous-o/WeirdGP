using UnrealBuildTool;

public class WeirdGP : ModuleRules
{
	public WeirdGP(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"Slate",
			"SlateCore",
			"Sockets",
			"Networking",
			"Json",
			"ImageWrapper",
			"ProceduralMeshComponent",
		});
	}
}
