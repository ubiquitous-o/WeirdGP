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
	bool bCircuit = false;   // a winding closed circuit (InitCircuit): Pts at even arc steps
	TArray<double> Curv;     // circuit: signed curvature (1/m, + left) at each of Pts
	FVector2D Half = FVector2D::ZeroVector;  // circuit: half size of its bounding box
	TArray<FVector2D> Pts;   // 2000 samples for Nearest() (stadium only)

	void Init(double BodyLength);  // course.py: R = 8, S = 16, half width = 3 body lengths
	void Init(double InR, double InS, double InHalfWidth);
	void InitStraight(double InLength, double InHalfWidth);
	/** The winding circuit: straights and arcs, about 150 Unit long, corners no tighter than
	 *  7 Unit (laid out for a half width of up to 3 Unit). Centred on the origin. */
	void InitCircuit(double Unit, double InHalfWidth);
	/** Corners as arc-length spans [From, To), with their turn (+1 left, -1 right). */
	struct FCorner { double From, To; double Turn; };
	TArray<FCorner> Corners() const;
	/** Stadium: wraps around. Straight: extends past both ends. */
	FVector2D Point(double Arc) const;
	FVector2D Tangent(double Arc) const;
	/** Arc length of the closest point and the distance to it. */
	void Nearest(const FVector2D& P, double& OutArc, double& OutDist) const;
	bool InCorner(double Arc) const;
	/** Stadium: wrap an arc-length difference into [-Length/2, Length/2). Straight: as is. */
	double WrapDelta(double D) const;
	/** Half size of the centre line's bounding box (x, y), centred on the origin. */
	FVector2D Extent() const { return bCircuit ? Half : bStraight ? FVector2D(S / 2, 0.0) : FVector2D(S / 2 + R, R); }
};
