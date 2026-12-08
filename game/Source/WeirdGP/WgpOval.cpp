#include "WgpOval.h"

void FWgpOval::Init(double BodyLength)
{
	Init(8.0 * BodyLength, 16.0 * BodyLength, 3.0 * BodyLength);
}

void FWgpOval::Init(double InR, double InS, double InHalfWidth)
{
	bStraight = false;
	R = InR;
	S = InS;
	HalfWidth = InHalfWidth;
	Length = 2.0 * S + 2.0 * UE_DOUBLE_PI * R;
	const int32 N = 2000;
	Pts.SetNum(N);
	for (int32 I = 0; I < N; ++I)
	{
		Pts[I] = Point(I * Length / N);
	}
}

void FWgpOval::InitStraight(double InLength, double InHalfWidth)
{
	bStraight = true;
	R = 0.0;
	S = InLength;
	HalfWidth = InHalfWidth;
	Length = InLength;
	Pts.Reset();
}

FVector2D FWgpOval::Point(double Arc) const
{
	if (bStraight)
	{
		return FVector2D(-S / 2 + Arc, 0.0);
	}
	double A = FMath::Fmod(Arc, Length);
	if (A < 0.0)
	{
		A += Length;
	}
	if (A < S)  // bottom straight, heading +x
	{
		return FVector2D(-S / 2 + A, -R);
	}
	A -= S;
	if (A < UE_DOUBLE_PI * R)  // right turn
	{
		const double Ang = -UE_DOUBLE_HALF_PI + A / R;
		return FVector2D(S / 2 + R * FMath::Cos(Ang), R * FMath::Sin(Ang));
	}
	A -= UE_DOUBLE_PI * R;
	if (A < S)  // top straight, heading -x
	{
		return FVector2D(S / 2 - A, R);
	}
	A -= S;
	const double Ang = UE_DOUBLE_HALF_PI + A / R;
	return FVector2D(-S / 2 + R * FMath::Cos(Ang), R * FMath::Sin(Ang));
}

FVector2D FWgpOval::Tangent(double Arc) const
{
	if (bStraight)
	{
		return FVector2D(1.0, 0.0);
	}
	return (Point(Arc + 0.01) - Point(Arc)).GetSafeNormal();
}

void FWgpOval::Nearest(const FVector2D& P, double& OutArc, double& OutDist) const
{
	if (bStraight)
	{
		OutArc = P.X + S / 2;
		OutDist = FMath::Abs(P.Y);
		return;
	}
	int32 Best = 0;
	double BestD2 = TNumericLimits<double>::Max();
	for (int32 I = 0; I < Pts.Num(); ++I)
	{
		const double D2 = FVector2D::DistSquared(Pts[I], P);
		if (D2 < BestD2)
		{
			BestD2 = D2;
			Best = I;
		}
	}
	OutArc = Best * Length / Pts.Num();
	OutDist = FMath::Sqrt(BestD2);
}

bool FWgpOval::InCorner(double Arc) const
{
	if (bStraight)
	{
		return false;
	}
	double A = FMath::Fmod(Arc, Length);
	if (A < 0.0)
	{
		A += Length;
	}
	const double Corner = UE_DOUBLE_PI * R;
	return (A >= S && A < S + Corner) || (A >= 2 * S + Corner);
}

double FWgpOval::WrapDelta(double D) const
{
	if (bStraight)
	{
		return D;
	}
	double W = FMath::Fmod(D + Length / 2, Length);
	if (W < 0.0)
	{
		W += Length;
	}
	return W - Length / 2;
}
