#include "WgpOval.h"

void FWgpOval::Init(double BodyLength)
{
	Init(8.0 * BodyLength, 16.0 * BodyLength, 3.0 * BodyLength);
}

void FWgpOval::Init(double InR, double InS, double InHalfWidth)
{
	bStraight = false;
	bCircuit = false;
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
	bCircuit = false;
	R = 0.0;
	S = InLength;
	HalfWidth = InHalfWidth;
	Length = InLength;
	Pts.Reset();
}

namespace
{
	// The circuit, in course units: counter-clockwise like the oval, start / finish on the
	// bottom straight. A: free straight lengths solved so the loop closes.
	struct FSeg { double Len, Radius, Deg; int32 Free; };
	const FSeg CircuitSegs[] = {
		{16, 0, 0, 0},     // main straight (start line at its first third)
		{0, 8, 90, 0},     // turn 1, left
		{4, 0, 0, 0},
		{0, 8, 45, 0},     // the esses: left, right, then a tight left
		{0, 8, -90, 0},
		{0, 7, 135, 0},
		{0, 0, 0, 1},      // back straight
		{0, 8, 90, 0},
		{0, 0, 0, 2},
		{0, 8, -45, 0},    // kink right, then the last corner onto the main straight
		{0, 7, 135, 0},
		{10, 0, 0, 0},
	};

	/** Walk the circuit in steps of Step (units); Out / OutCurv get every point. Returns the end. */
	FVector2D Trace(double A, double B, double Step, TArray<FVector2D>* Out, TArray<double>* OutCurv)
	{
		FVector2D X(0.0, 0.0);
		double H = 0.0;
		for (const FSeg& G : CircuitSegs)
		{
			const double Len = G.Free == 1 ? A : G.Free == 2 ? B : G.Radius > 0.0 ? G.Radius * FMath::DegreesToRadians(FMath::Abs(G.Deg)) : G.Len;
			const int32 N = FMath::Max(1, FMath::RoundToInt(Len / Step));
			const double K = G.Radius > 0.0 ? FMath::Sign(G.Deg) / G.Radius : 0.0;
			for (int32 I = 0; I < N; ++I)
			{
				if (Out)
				{
					Out->Add(X);
					OutCurv->Add(K);
				}
				const double D = Len / N;
				const double H1 = H + K * D;
				X += FVector2D(FMath::Cos(0.5 * (H + H1)), FMath::Sin(0.5 * (H + H1))) * D;
				H = H1;
			}
		}
		return X;
	}
}

void FWgpOval::InitCircuit(double Unit, double InHalfWidth)
{
	bStraight = false;
	bCircuit = true;
	HalfWidth = InHalfWidth;
	// The end is linear in the two free lengths: solve for a closed loop.
	const double Step = 0.05;
	const FVector2D E0 = Trace(0.0, 0.0, Step, nullptr, nullptr);
	const FVector2D Ea = Trace(1.0, 0.0, Step, nullptr, nullptr) - E0;
	const FVector2D Eb = Trace(0.0, 1.0, Step, nullptr, nullptr) - E0;
	const double Det = Ea.X * Eb.Y - Ea.Y * Eb.X;
	const double A = (-E0.X * Eb.Y + E0.Y * Eb.X) / Det;
	const double B = (-Ea.X * E0.Y + Ea.Y * E0.X) / Det;
	TArray<FVector2D> P;
	Curv.Reset();
	Trace(A, B, Step, &P, &Curv);
	// Even arc steps (each segment's step is close to Step; respace exactly).
	FVector2D Lo(TNumericLimits<double>::Max()), Hi(-TNumericLimits<double>::Max());
	double Len = 0.0;
	for (int32 I = 0; I < P.Num(); ++I)
	{
		Len += FVector2D::Distance(P[I], P[(I + 1) % P.Num()]);
		Lo = FVector2D::Min(Lo, P[I]);
		Hi = FVector2D::Max(Hi, P[I]);
	}
	const FVector2D Mid = (Lo + Hi) / 2;
	Pts.SetNum(P.Num());
	for (int32 I = 0; I < P.Num(); ++I)
	{
		Pts[I] = (P[I] - Mid) * Unit;
		Curv[I] /= Unit;
	}
	Length = Len * Unit;
	Half = (Hi - Lo) / 2 * Unit;
	R = 7.0 * Unit;  // the tightest corner
	S = 0.0;
}

TArray<FWgpOval::FCorner> FWgpOval::Corners() const
{
	TArray<FCorner> Out;
	if (bStraight)
	{
		return Out;
	}
	if (!bCircuit)
	{
		const double PiR = UE_DOUBLE_PI * R;
		Out.Add({S, S + PiR, 1.0});
		Out.Add({2 * S + PiR, 2 * S + 2 * PiR, 1.0});
		return Out;
	}
	const double Ds = Length / Pts.Num();
	for (int32 I = 0; I < Curv.Num();)
	{
		if (Curv[I] == 0.0)
		{
			++I;
			continue;
		}
		const double Turn = FMath::Sign(Curv[I]);
		int32 J = I;
		while (J < Curv.Num() && FMath::Sign(Curv[J]) == Turn)
		{
			++J;
		}
		Out.Add({I * Ds, J * Ds, Turn});
		I = J;
	}
	return Out;
}

FVector2D FWgpOval::Point(double Arc) const
{
	if (bStraight)
	{
		return FVector2D(-S / 2 + Arc, 0.0);
	}
	if (bCircuit)
	{
		double A = FMath::Fmod(Arc, Length);
		if (A < 0.0)
		{
			A += Length;
		}
		const double F = A / Length * Pts.Num();
		const int32 I = FMath::Min(FMath::FloorToInt(F), Pts.Num() - 1);
		return FMath::Lerp(Pts[I], Pts[(I + 1) % Pts.Num()], F - I);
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
	if (bCircuit)
	{
		return Curv[FMath::Min(FMath::FloorToInt(A / Length * Curv.Num()), Curv.Num() - 1)] != 0.0;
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
