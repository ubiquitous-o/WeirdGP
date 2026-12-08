#pragma once

#include "CoreMinimal.h"

/**
 * Stadium-shaped centre line, counter-clockwise, sized in body lengths.
 * Same as lab/wgp/course.py Oval (MuJoCo frame, metres).
 */
struct FWgpOval
{
	double R = 0.0;          // corner radius
	double S = 0.0;          // straight length
	double HalfWidth = 0.0;  // allowed distance from the centre line
	double Length = 0.0;
	TArray<FVector2D> Pts;   // 2000 samples for Nearest()

	void Init(double BodyLength);  // course.py: R = 8, S = 16, half width = 3 body lengths
	void Init(double InR, double InS, double InHalfWidth);
	FVector2D Point(double Arc) const;
	FVector2D Tangent(double Arc) const;
	/** Arc length of the closest sample and the distance to it. */
	void Nearest(const FVector2D& P, double& OutArc, double& OutDist) const;
	bool InCorner(double Arc) const;
	/** Wrap an arc-length difference into [-Length/2, Length/2). */
	double WrapDelta(double D) const;
};
