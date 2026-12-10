#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"
#include "GameFramework/Actor.h"
#include "WgpTypes.h"
#include "WgpShowroom.generated.h"

class ACameraActor;
class AExponentialHeightFog;
class AWgpMachineActor;
class FJsonValue;
class UMaterialInstanceDynamic;
class UPointLightComponent;
class USpotLightComponent;
class UStaticMeshComponent;
class UWgpSimSubsystem;
struct FWgpGlbAsset;

/** One machine on the showroom ring. Sizes in cm (Unreal units); machines are real size. */
struct FWgpShowSlot
{
	FWgpEntry Entry;
	double Mass = 0.0;        // kg, from the sim
	double BodyLength = 0.0;  // m
	AWgpMachineActor* Visual = nullptr;  // null until its glb has loaded
	UStaticMeshComponent* Rim = nullptr;  // glowing ring under the pedestal (picked = red)
	UMaterialInstanceDynamic* RimMat = nullptr;
	TArray<FTransform> Prev, Cur;  // body poses from the sim, MuJoCo origin, Unreal units
	double EmoteT = -1.0;     // seconds into the emote, < 0: idle
	double Spin = 0.0;        // degrees the machine has turned on its pedestal (focused: keeps turning)
	bool bPicked = false;

	// Loading: the glb is read and decoded on the thread pool, then built on the game thread.
	TArray<FString> BodyNames;
	TArray<TArray<TSharedPtr<FJsonValue>>> Geoms;
	FString Glb;
	TFuture<TSharedPtr<FWgpGlbAsset>> Load;
	bool bLoaded = false;
	double ShownAt = -1.0;    // world seconds the machine appeared (pop-in)

	// Size from the sim's box around the machine at rest (collision geoms).
	FVector PivotLocal = FVector::ZeroVector;  // centre of the box in the root body's frame: turned about this
	double Rxy = 10.0;        // half the box's diagonal on the floor: radius it sweeps when turning
	double Height = 10.0;     // box height
	double PedR = 20.0;       // pedestal radius
	double Theta = 0.0;       // angle of the slot around the ring (radians)
	double CamDist = 100.0;   // camera distance that frames it
	double CamElev = 20.0;    // camera elevation (degrees down) for it: flat machines are seen from higher
};

/**
 * The machine select stage: every machine at its real size on a pedestal around a ring, the
 * focused one at the front under a spotlight, turning slowly about its vertical axis, with the
 * camera pulled in or out to frame it. The machines stand in the sim with their joints held
 * (no policy); Emote() makes one flex its joints for a moment. The menu draws the text on top.
 * The machines' meshes load in the background and appear one by one (GetLoaded()).
 */
UCLASS()
class WEIRDGP_API AWgpShowroom : public AActor
{
	GENERATED_BODY()

public:
	AWgpShowroom();

	bool Begin(const TArray<FWgpEntry>& Machines, FString& OutError);
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	/** Turn the ring by Steps (wraps around). */
	void Step(int32 Steps);
	int32 GetFocus() const;
	double GetFocusTime() const { return FocusTime; }
	void Emote(int32 Index);
	bool IsEmoting() const;
	void SetPicked(int32 Index, bool bPicked);
	/** Machine shown in slot Index is now Entry (another run of the same machine). */
	void SetEntry(int32 Index, const FWgpEntry& Entry);
	const TArray<FWgpShowSlot>& GetSlots() const { return Slots; }
	ACameraActor* GetCamera() const { return Camera; }
	const FString& GetError() const { return Error; }
	/** Machines whose mesh is on stage so far (of GetSlots().Num()). */
	int32 GetLoaded() const;
	bool IsFocusLoaded() const;
	/** Where the focused machine sits on screen, as fractions from the left / top (the select
	 *  screen: 0.45, 0.40; the title puts its featured machine to the right). */
	void SetFraming(double InScreenX, double InScreenY, double InScale = 1.0) { ScreenX = InScreenX; ScreenY = InScreenY; FrameScale = InScale; }

private:
	bool StepSim();
	void Place(double Alpha, float DeltaSeconds);
	void FinishLoads();
	void Layout();
	/** Ring angle of the (fractional) slot index Raw: slot angles are spaced by pedestal size. */
	double AngleAt(double Raw) const;
	UStaticMeshComponent* AddMesh(UStaticMesh* Mesh, const FTransform& T, UMaterialInterface* Mat, bool bShadow = true);

	UPROPERTY()
	TArray<TObjectPtr<AActor>> Spawned;

	UPROPERTY()
	TObjectPtr<ACameraActor> Camera;

	UPROPERTY()
	TObjectPtr<USpotLightComponent> Spot;

	UPROPERTY()
	TObjectPtr<UPointLightComponent> BackLight;

	UWgpSimSubsystem* Sim = nullptr;
	TArray<FWgpShowSlot> Slots;
	bool bSimStarted = false;
	FString Error;
	double Dt = 0.02;
	double Accum = 0.0;
	int32 FocusRaw = 0;     // unbounded, so the ring always turns the short way
	double Ring = 0.0;      // smoothed FocusRaw
	double FocusTime = 0.0; // world seconds when the focus last changed
	double Clock = 0.0;
	double Push = 0.0;      // camera push-in during an emote, 0..1
	double Radius = 450.0;  // cm
	double BeginTime = 0.0; // FPlatformTime seconds when Begin started (load timing)
	bool bAllLoadedLogged = false;
	// Camera, smoothed towards the focused machine's framing.
	FVector CamTarget = FVector::ZeroVector;
	double CamDist = 300.0;
	double CamElev = 20.0;
	bool bCamInit = false;
	double ScreenX = 0.45, ScreenY = 0.40;
	double FrameScale = 1.0;  // size on screen relative to the select screen's framing
};
