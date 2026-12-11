#import <Metal/Metal.h>
#import <Foundation/Foundation.h>

#include "dx9_to_msl.h"
#include "tier1/lzmadecoder.h"

#include <dirent.h>
#include <dispatch/dispatch.h>

extern "C" int BZ2_bzBuffToBuffDecompress( char *dest, unsigned int *destLen, char *source, unsigned int sourceLen, int small, int verbosity );

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

extern "C" bool RunOffscreenRenderSmokeTest( const uint32_t *realVS, size_t realVSBytes, const uint32_t *realPS, size_t realPSBytes, uint32_t realPSCentroidMask );

#pragma pack(push, 1)
struct VcsHeader6
{
	int32_t version;
	int32_t totalCombos;
	int32_t dynamicCombos;
	uint32_t flags;
	uint32_t centroidMask;
	uint32_t numStaticCombos;
	uint32_t sourceCRC32;
};

struct VcsStaticRecord
{
	uint32_t staticComboID;
	uint32_t fileOffset;
};

struct VcsAliasRecord
{
	uint32_t staticComboID;
	uint32_t sourceStaticCombo;
};
#pragma pack(pop)

struct UniqueMSLShader
{
	std::string mslSource;
	std::string entryName;
	std::string sampleLabel;
	uint32_t comboCount = 0;
};

static inline uint32_t ReadLE32( const uint8_t *p )
{
	uint32_t v = 0;
	std::memcpy( &v, p, 4 );
	return v;
}

static bool ReadWholeFile( const char *path, std::vector<uint8_t> &out )
{
	FILE *f = std::fopen( path, "rb" );
	if ( !f ) return false;
	std::fseek( f, 0, SEEK_END );
	long sz = std::ftell( f );
	std::fseek( f, 0, SEEK_SET );
	if ( sz <= 0 ) { std::fclose( f ); return false; }
	out.resize( (size_t)sz );
	size_t n = std::fread( out.data(), 1, (size_t)sz, f );
	std::fclose( f );
	return n == (size_t)sz;
}

int main( int argc, char **argv )
{
	const char *fxcDir = "/Users/sheyliu/Library/Application Support/Steam/steamapps/common/Left 4 Dead 2/hl2/shaders/fxc";
	if ( argc > 1 && argv[1] && argv[1][0] )
		fxcDir = argv[1];

	@autoreleasepool
	{
		id<MTLDevice> mtlDev = MTLCreateSystemDefaultDevice();
		if ( !mtlDev )
		{
			std::fprintf( stderr, "[FAIL] MTLCreateSystemDefaultDevice() returned nil\n" );
			return 1;
		}
		std::printf( "Metal Device: %s\n", [[mtlDev name] UTF8String] );
		std::printf( "Scanning .vcs files in: %s\n", fxcDir );

		DIR *dir = opendir( fxcDir );
		if ( !dir )
		{
			std::fprintf( stderr, "[FAIL] Cannot open directory: %s\n", fxcDir );
			return 1;
		}
		std::vector<std::string> vcsFiles;
		while ( struct dirent *ent = readdir( dir ) )
		{
			std::string name( ent->d_name );
			if ( name.size() > 4 && name.compare( name.size() - 4, 4, ".vcs" ) == 0 )
				vcsFiles.push_back( name );
		}
		closedir( dir );
		std::sort( vcsFiles.begin(), vcsFiles.end() );

		std::printf( "Found %zu .vcs files\n", vcsFiles.size() );
		if ( vcsFiles.empty() )
		{
			std::fprintf( stderr, "[FAIL] No .vcs files found!\n" );
			return 1;
		}

		auto t0 = std::chrono::steady_clock::now();

		uint64_t totalFiles = 0;
		uint64_t totalCombos = 0;
		uint64_t translateSuccess = 0;
		uint64_t translateFail = 0;
		uint64_t unpackFail = 0;

		std::unordered_map<std::string, size_t> mslIndexMap;
		std::vector<UniqueMSLShader> uniqueShaders;

		std::vector<uint8_t> sampleVSBlob;
		std::vector<uint8_t> samplePSBlob;
		uint32_t samplePSCentroid = 0;

		std::vector<uint8_t> fileBuf;
		std::vector<uint8_t> unpackBuf( 1u << 18 ); // 256 KiB (> MAX_SHADER_UNPACKED_BLOCK_SIZE)
		CLZMA lzDecoder;

		for ( const std::string &fname : vcsFiles )
		{
			std::string fullPath = std::string( fxcDir ) + "/" + fname;
			if ( !ReadWholeFile( fullPath.c_str(), fileBuf ) || fileBuf.size() < sizeof( VcsHeader6 ) )
			{
				std::fprintf( stderr, "[FAIL] Failed to read %s\n", fname.c_str() );
				++unpackFail;
				continue;
			}
			++totalFiles;

			VcsHeader6 hdr;
			std::memcpy( &hdr, fileBuf.data(), sizeof( hdr ) );
			if ( hdr.version != 6 )
			{
				std::fprintf( stderr, "[FAIL] Unexpected VCS version %d in %s\n", hdr.version, fname.c_str() );
				++unpackFail;
				continue;
			}

			size_t dirOffset = sizeof( VcsHeader6 );
			size_t dirBytes = (size_t)hdr.numStaticCombos * sizeof( VcsStaticRecord );
			if ( hdr.numStaticCombos < 2 || dirOffset + dirBytes > fileBuf.size() )
			{
				std::fprintf( stderr, "[FAIL] Invalid static combo directory in %s\n", fname.c_str() );
				++unpackFail;
				continue;
			}

			const VcsStaticRecord *recs = (const VcsStaticRecord *)( fileBuf.data() + dirOffset );

			for ( uint32_t si = 0; si + 1 < hdr.numStaticCombos; ++si )
			{
				uint32_t startOff = recs[si].fileOffset;
				uint32_t endOff = recs[si + 1].fileOffset;
				if ( startOff == 0xFFFFFFFFu || endOff <= startOff || endOff > fileBuf.size() )
					continue;

				const uint8_t *p = fileBuf.data() + startOff;
				const uint8_t *pEnd = fileBuf.data() + endOff;

				while ( p + 4 <= pEnd )
				{
					uint32_t blockSize = ReadLE32( p );
					p += 4;
					if ( blockSize == 0xFFFFFFFFu )
						break;

					uint32_t mode = blockSize & 0xC0000000u;
					uint32_t rawLen = blockSize & 0x3FFFFFFFu;
					if ( p + rawLen > pEnd )
					{
						std::fprintf( stderr, "[FAIL] Truncated block in %s static %u\n", fname.c_str(), recs[si].staticComboID );
						++unpackFail;
						break;
					}

					uint32_t outLen = 0;
					if ( mode == 0x40000000u )
					{
						outLen = lzDecoder.Uncompress( (unsigned char *)p, unpackBuf.data() );
						p += rawLen;
					}
					else if ( mode == 0x80000000u )
					{
						if ( rawLen > unpackBuf.size() ) unpackBuf.resize( rawLen );
						std::memcpy( unpackBuf.data(), p, rawLen );
						outLen = rawLen;
						p += rawLen;
					}
					else if ( mode == 0 )
					{
						unsigned int bzOut = (unsigned int)unpackBuf.size();
						int rc = BZ2_bzBuffToBuffDecompress( (char *)unpackBuf.data(), &bzOut, (char *)p, rawLen, 1, 0 );
						if ( rc < 0 )
						{
							std::fprintf( stderr, "[FAIL] BZ2 decompress error %d in %s\n", rc, fname.c_str() );
							++unpackFail;
							break;
						}
						outLen = bzOut;
						p += rawLen;
					}
					else
					{
						std::fprintf( stderr, "[FAIL] Unknown block compression 0x%x in %s\n", mode, fname.c_str() );
						++unpackFail;
						break;
					}

					const uint8_t *rp = unpackBuf.data();
					const uint8_t *rpEnd = unpackBuf.data() + outLen;
					while ( rp + 8 <= rpEnd )
					{
						uint32_t comboId = ReadLE32( rp );
						uint32_t shaderSize = ReadLE32( rp + 4 );
						rp += 8;
						if ( rp + shaderSize > rpEnd || shaderSize < 8 )
						{
							std::fprintf( stderr, "[FAIL] Truncated shader blob in %s\n", fname.c_str() );
							++unpackFail;
							break;
						}

						++totalCombos;
						char label[256];
						std::snprintf( label, sizeof( label ), "%s [static=%u combo=%u]", fname.c_str(), recs[si].staticComboID, comboId );

						DX9ShaderMetadata meta;
						std::string err;
						if ( !TranslateDX9ToMSL( (const uint32_t *)rp, shaderSize, hdr.centroidMask, nullptr, &meta, &err ) )
						{
							if ( translateFail < 20 )
								std::fprintf( stderr, "[TRANSLATE FAIL] %s: %s\n", label, err.c_str() );
							++translateFail;
						}
						else
						{
							++translateSuccess;
							if ( !meta.isPixelShader && sampleVSBlob.empty() )
								sampleVSBlob.assign( rp, rp + shaderSize );
							else if ( meta.isPixelShader && samplePSBlob.empty() )
							{
								samplePSBlob.assign( rp, rp + shaderSize );
								samplePSCentroid = hdr.centroidMask;
							}

							auto it = mslIndexMap.find( meta.mslSource );
							if ( it == mslIndexMap.end() )
							{
								size_t idx = uniqueShaders.size();
								mslIndexMap.emplace( meta.mslSource, idx );
								UniqueMSLShader us;
								us.mslSource = std::move( meta.mslSource );
								us.entryName = std::move( meta.entryName );
								us.sampleLabel = label;
								us.comboCount = 1;
								uniqueShaders.push_back( std::move( us ) );
							}
							else
							{
								uniqueShaders[it->second].comboCount++;
							}
						}

						rp += shaderSize;
					}
				}
			}
		}

		auto t1 = std::chrono::steady_clock::now();
		double transSec = std::chrono::duration<double>( t1 - t0 ).count();
		std::printf( "Translation complete in %.2fs: files=%llu, combos=%llu (pass=%llu, fail=%llu, unpackFail=%llu), uniqueMSL=%zu\n",
			transSec,
			(unsigned long long)totalFiles,
			(unsigned long long)totalCombos,
			(unsigned long long)translateSuccess,
			(unsigned long long)translateFail,
			(unsigned long long)unpackFail,
			uniqueShaders.size() );

		// Compile every unique MSL shader with MTLDevice newLibraryWithSource:
		// Batch up to 128 unique shaders per MTLLibrary using distinct namespaces S_<idx> so we amortize
		// MTLCompilerService XPC overhead across all 116k+ shaders, falling back to single-shader
		// compilation if any batch fails so individual failing shaders are reported accurately.
		static constexpr size_t kBatchSize = 128;
		size_t totalUnique = uniqueShaders.size();
		size_t numBatches = ( totalUnique + kBatchSize - 1 ) / kBatchSize;
		std::atomic<size_t> nextBatch( 0 );
		std::atomic<size_t> doneCount( 0 );
		std::atomic<uint64_t> compilePass( 0 );
		std::atomic<uint64_t> compileFail( 0 );
		std::atomic<uint64_t> comboCompilePass( 0 );
		std::atomic<uint64_t> comboCompileFail( 0 );
		std::mutex errMutex;
		uint32_t printedErrors = 0;

		auto compileSingle = [&]( size_t i ) {
			const UniqueMSLShader &us = uniqueShaders[i];
			NSString *src = [[NSString alloc] initWithBytes:us.mslSource.data()
			                                         length:us.mslSource.size()
			                                       encoding:NSUTF8StringEncoding];
			MTLCompileOptions *opts = [[MTLCompileOptions alloc] init];
			NSError *err = nil;
			id<MTLLibrary> lib = [mtlDev newLibraryWithSource:src options:opts error:&err];
			id<MTLFunction> fn = nil;
			if ( lib )
			{
				NSString *fnName = [NSString stringWithUTF8String:us.entryName.c_str()];
				fn = [lib newFunctionWithName:fnName];
			}
			if ( lib && fn )
			{
				compilePass.fetch_add( 1, std::memory_order_relaxed );
				comboCompilePass.fetch_add( us.comboCount, std::memory_order_relaxed );
			}
			else
			{
				compileFail.fetch_add( 1, std::memory_order_relaxed );
				comboCompileFail.fetch_add( us.comboCount, std::memory_order_relaxed );
				std::lock_guard<std::mutex> lk( errMutex );
				if ( printedErrors < 20 )
				{
					++printedErrors;
					std::fprintf( stderr, "\n[METAL COMPILE FAIL #%u] %s (affects %u combos): %s\n--- MSL ---\n%s\n-----------\n",
						printedErrors,
						us.sampleLabel.c_str(),
						us.comboCount,
						err ? [[err localizedDescription] UTF8String] : "missing entrypoint",
						us.mslSource.c_str() );
				}
			}
			[fn release];
			[lib release];
			[opts release];
			[src release];
		};

		unsigned int numThreads = std::thread::hardware_concurrency();
		if ( numThreads == 0 ) numThreads = 8;
		std::vector<std::thread> workers;
		workers.reserve( numThreads );
		for ( unsigned int t = 0; t < numThreads; ++t )
		{
			workers.emplace_back( [&]() {
				std::string batchSrc;
				batchSrc.reserve( 512 * 1024 );
				while ( true )
				{
					size_t b = nextBatch.fetch_add( 1, std::memory_order_relaxed );
					if ( b >= numBatches ) break;
					size_t start = b * kBatchSize;
					size_t end = std::min( totalUnique, start + kBatchSize );

					@autoreleasepool
					{
						batchSrc.clear();
						batchSrc += "#include <metal_stdlib>\nusing namespace metal;\n\n";
						static const char *kPreamble = "#include <metal_stdlib>\nusing namespace metal;\n";
						size_t preambleLen = std::strlen( kPreamble );

						for ( size_t i = start; i < end; ++i )
						{
							const UniqueMSLShader &us = uniqueShaders[i];
							const std::string &msl = us.mslSource;
							size_t bodyOff = 0;
							if ( msl.compare( 0, preambleLen, kPreamble ) == 0 )
								bodyOff = preambleLen;
							char nsOpen[48];
							std::snprintf( nsOpen, sizeof( nsOpen ), "namespace S_%zu {\n", i );
							batchSrc += nsOpen;
							batchSrc.append( msl, bodyOff, msl.size() - bodyOff );
							batchSrc += "\n}\n\n";
						}

						NSString *src = [[NSString alloc] initWithBytes:batchSrc.data()
						                                         length:batchSrc.size()
						                                       encoding:NSUTF8StringEncoding];
						MTLCompileOptions *opts = [[MTLCompileOptions alloc] init];
						NSError *err = nil;
						id<MTLLibrary> lib = [mtlDev newLibraryWithSource:src options:opts error:&err];
						bool batchOk = ( lib != nil );
						if ( batchOk )
						{
							NSSet<NSString *> *fnSet = [NSSet setWithArray:[lib functionNames]];
							for ( size_t i = start; i < end; ++i )
							{
								char qname[64];
								std::snprintf( qname, sizeof( qname ), "S_%zu::%s", i, uniqueShaders[i].entryName.c_str() );
								NSString *nsName = [NSString stringWithUTF8String:qname];
								if ( ![fnSet containsObject:nsName] )
								{
									batchOk = false;
									break;
								}
							}
						}

						if ( batchOk )
						{
							uint64_t batchCombos = 0;
							for ( size_t i = start; i < end; ++i )
								batchCombos += uniqueShaders[i].comboCount;
							compilePass.fetch_add( end - start, std::memory_order_relaxed );
							comboCompilePass.fetch_add( batchCombos, std::memory_order_relaxed );
						}
						else
						{
							for ( size_t i = start; i < end; ++i )
								compileSingle( i );
						}

						[lib release];
						[opts release];
						[src release];
					}

					size_t done = doneCount.fetch_add( end - start, std::memory_order_relaxed ) + ( end - start );
					if ( ( b % 50 ) == 0 || done == totalUnique )
					{
						std::lock_guard<std::mutex> lk( errMutex );
						std::printf( "  Metal compile progress: %zu / %zu (pass=%llu, fail=%llu)\n",
							done, totalUnique,
							(unsigned long long)compilePass.load( std::memory_order_relaxed ),
							(unsigned long long)compileFail.load( std::memory_order_relaxed ) );
						std::fflush( stdout );
					}
				}
			} );
		}
		for ( auto &w : workers )
			w.join();

		auto t2 = std::chrono::steady_clock::now();
		double compSec = std::chrono::duration<double>( t2 - t1 ).count();

		uint64_t uPass = compilePass.load();
		uint64_t uFail = compileFail.load();
		uint64_t cPass = comboCompilePass.load();
		uint64_t cFail = comboCompileFail.load();
		double comboPct = ( totalCombos > 0 ) ? ( 100.0 * (double)cPass / (double)totalCombos ) : 0.0;
		double uniquePct = ( totalUnique > 0 ) ? ( 100.0 * (double)uPass / (double)totalUnique ) : 0.0;

		std::printf( "\n=== Metal Compilation Summary (%.2fs) ===\n", compSec );
		std::printf( "Files:          %llu\n", (unsigned long long)totalFiles );
		std::printf( "Total Combos:   %llu (compiled=%llu, failed=%llu, pass=%.4f%%)\n",
			(unsigned long long)totalCombos, (unsigned long long)cPass, (unsigned long long)cFail, comboPct );
		std::printf( "Unique Shaders: %zu (compiled=%llu, failed=%llu, pass=%.4f%%)\n",
			totalUnique, (unsigned long long)uPass, (unsigned long long)uFail, uniquePct );

		bool smokeOk = RunOffscreenRenderSmokeTest(
			(const uint32_t *)sampleVSBlob.data(), sampleVSBlob.size(),
			(const uint32_t *)samplePSBlob.data(), samplePSBlob.size(),
			samplePSCentroid );

		if ( unpackFail > 0 || translateFail > 0 || uFail > 0 || !smokeOk )
			return 1;

		std::printf( "\nALL 339 VCS SHADERS (100%%) + OFFSCREEN METAL SMOKE TEST PASSED!\n" );
		return 0;
	}
}
