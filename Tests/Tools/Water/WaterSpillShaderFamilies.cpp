// Standalone validation-only CPU test. Compile with the real spill/Ocean
// qualifier implementations; no device, frame, queue or GPU is simulated.
#include "Renderer/RHI/Vulkan/VulkanWaterSpillPipeline.h"
#include "Renderer/RHI/Vulkan/VulkanWaterOceanShape.h"
#include <fstream>
#include <iostream>
#include <filesystem>
#include <stdexcept>
using namespace TerraEngine::Renderer::Vulkan;
int main(int argc,char**argv)
{
	if(argc!=2)return 2;const std::filesystem::path root=argv[1];unsigned checks=0;
	const auto expect=[&](bool value){++checks;if(!value)throw std::runtime_error("Water spill shader family regression at check "+std::to_string(checks));};
	const auto read=[&](const char* name){std::ifstream f(root/name,std::ios::binary|std::ios::ate);const auto count=f.tellg();if(count<=0||std::size_t(count)%4)throw std::runtime_error("Missing real compiled shader");std::vector<std::uint32_t> words(std::size_t(count)/4);f.seekg(0);f.read(reinterpret_cast<char*>(words.data()),count);return words;};
	const auto ordinary=read("base-mesh.spv"),mesh=read("spill-mesh.spv");
	expect(QualifiesWaterSpillMeshShader(ordinary,false));expect(!QualifiesWaterSpillMeshShader(ordinary,true));
	expect(QualifiesWaterSpillMeshShader(mesh,true));expect(!QualifiesWaterSpillMeshShader(mesh,false));
	const std::array<const char*,3> names{"finite-spill.spv","ocean-spill.spv","rectangle-spill.spv"};
	for(unsigned family=0;family<3;++family){auto words=read(names[family]);expect(QualifiesWaterSpillOpticalFragment(words));
		// The actual native marker parser must accept exactly one compatible
		// optics family, rejecting finite/Ocean/cutout substitution both ways.
		for(unsigned candidate=0;candidate<3;++candidate)expect(QualifiesOceanShapeShader(words,OceanShapeMode(candidate))==(candidate==family));
		words.pop_back();expect(!QualifiesOceanShapeShader(words,OceanShapeMode(family)));
	}
	const auto base=read("base-optics.spv");expect(QualifiesOceanShapeShader(base,OceanShapeMode::LegacyFinite));expect(!QualifiesWaterSpillOpticalFragment(base));
	std::cout<<checks<<" actual SPIR-V/native qualifier checks PASS; no GPU execution claimed\n";
}
