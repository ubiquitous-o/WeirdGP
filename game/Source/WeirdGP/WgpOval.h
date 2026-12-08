#pragma once

#include "CoreMinimal.h"

/**
 * The course's centre line, MuJoCo frame, metres. Either a stadium (counter-clockwise,
 * same as lab/wgp/course.py Oval) or a straight from start (arc 0) to goal (arc Length)
 * along +x, for machines that cannot turn (one-hinge machines only go back and forth).
 */
struct FWgpOval
{
	double R = 0.0;          // corner radius (0 for the straight)
	double S = 0.0;          // straight length
	double HalfWidth = 0.0;  // allowed distance from the centre line
	double Length = 0.0;     // one lap, or start to goal
	bool bStraight = false;
	TArray<FVector2D> Pts;   // 2000 samples for Nearest() (stadium only)

	void Init(double BodyLength);  // course.py: R = 8, S = 16, half width = 3 body lengths
	void Init(double InR, double InS, double InHalfWidth);
	void InitStraight(double InLength, double InHalfWidth);
	/** Stadium: wraps around. Straight: extends past both ends. */
	FVector2D Point(double Arc) const;
	FVector2D Tangent(double Arc) const;
	/** Arc length of the closest point and the distance to it. */
	void Nearest(const FVector2D& P, double& OutArc, double& OutDist) const;
	bool InCorner(double Arc) const;
	/** Stadium: wrap an arc-length difference into [-Length/2, Length/2). Straight: as is. */
	double WrapDelta(double D) const;
	/** Half size of the centre line's bounding box (x, y), centred on the origin. */
	FVector2D Extent() const { return bStraight ? FVector2D(S / 2, 0.0) : FVector2D(S / 2 + R, R); }
};
