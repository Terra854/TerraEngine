// Test-side narrowband measurement, not a Water simulation or native receipt.
// Coefficients come from actual sampled heights; no omega/time-derived group
// position or theoretical group velocity is substituted for those samples.
#pragma once
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <utility>
namespace TerraEngine::TestSupport::WaterVisible
{
	struct EnvelopeHeightSample {double crossShoreMetres=0,heightMetres=0;};
	struct MeasuredEnvelopeFit
	{
		std::array<double,2> waveNumbers{};
		// cos(k0*x), sin(k0*x), cos(k1*x), sin(k1*x), in this exact order.
		std::array<double,4> coefficients{};
		double rms=0;
	};
	inline std::optional<MeasuredEnvelopeFit> FitMeasuredEnvelope(std::span<const EnvelopeHeightSample> samples,
		std::array<double,2> waveNumbers)
	{
		if(samples.size()<32||samples.size()>4096||!std::isfinite(waveNumbers[0])||!std::isfinite(waveNumbers[1])
			||waveNumbers[0]<=0||waveNumbers[1]<=waveNumbers[0]||waveNumbers[1]>waveNumbers[0]*1.25)return {};
		double matrix[4][5]{};
		for(const auto& s:samples){if(!std::isfinite(s.crossShoreMetres)||!std::isfinite(s.heightMetres))return {};
			const std::array<double,4> row={std::cos(waveNumbers[0]*s.crossShoreMetres),std::sin(waveNumbers[0]*s.crossShoreMetres),
				std::cos(waveNumbers[1]*s.crossShoreMetres),std::sin(waveNumbers[1]*s.crossShoreMetres)};
			for(unsigned i=0;i<4;++i){for(unsigned j=0;j<4;++j)matrix[i][j]+=row[i]*row[j];matrix[i][4]+=row[i]*s.heightMetres;}}
		// Bounded pivoted least squares. A short/degenerate window rejects instead
		// of creating an apparently precise packet from an ill-conditioned fit.
		for(unsigned column=0;column<4;++column){unsigned pivot=column;for(unsigned row=column+1;row<4;++row)if(std::abs(matrix[row][column])>std::abs(matrix[pivot][column]))pivot=row;
			if(std::abs(matrix[pivot][column])<double(samples.size())*1e-10)return {};
			for(unsigned j=0;j<5;++j)std::swap(matrix[column][j],matrix[pivot][j]);const double divisor=matrix[column][column];
			for(unsigned j=column;j<5;++j)matrix[column][j]/=divisor;
			for(unsigned row=0;row<4;++row)if(row!=column){const double factor=matrix[row][column];for(unsigned j=column;j<5;++j)matrix[row][j]-=factor*matrix[column][j];}}
		MeasuredEnvelopeFit fit;fit.waveNumbers=waveNumbers;for(unsigned i=0;i<4;++i){fit.coefficients[i]=matrix[i][4];if(!std::isfinite(fit.coefficients[i]))return {};}
		double error=0;for(const auto& s:samples){double reconstructed=0;for(unsigned i=0;i<2;++i)reconstructed+=fit.coefficients[2*i]*std::cos(waveNumbers[i]*s.crossShoreMetres)+fit.coefficients[2*i+1]*std::sin(waveNumbers[i]*s.crossShoreMetres);
			const double residual=reconstructed-s.heightMetres;error+=residual*residual;}
		fit.rms=std::sqrt(error/double(samples.size()));return std::isfinite(fit.rms)?std::optional(fit):std::nullopt;
	}
	struct MeasuredEnvelopeSection {double amplitude=0,squaredEnvelopeGradient=0,squaredEnvelopeCurvature=0;};
	inline MeasuredEnvelopeSection EvaluateMeasuredEnvelope(const MeasuredEnvelopeFit& fit,double x)
	{
		// Reconstruct the analytic quadrature of the two fitted spatial bands.
		// Its envelope is periodic beat modulation, not a finite packet claim.
		double real=0,imaginary=0,realPrime=0,imaginaryPrime=0,realSecond=0,imaginarySecond=0;
		for(unsigned i=0;i<2;++i){const double k=fit.waveNumbers[i],c=fit.coefficients[2*i],s=fit.coefficients[2*i+1];
			const double r=c*std::cos(k*x)+s*std::sin(k*x),im=c*std::sin(k*x)-s*std::cos(k*x);
			real+=r;imaginary+=im;realPrime-=k*im;imaginaryPrime+=k*r;realSecond-=k*k*r;imaginarySecond-=k*k*im;}
		return {std::hypot(real,imaginary),2*(real*realPrime+imaginary*imaginaryPrime),
			2*(realPrime*realPrime+imaginaryPrime*imaginaryPrime+real*realSecond+imaginary*imaginarySecond)};
	}
}
