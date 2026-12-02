// ScriptGlue.h — Contains declarations for the Script Glue file-specific types, helper functions, and module integration code used by native script glue, exported C# vtables, and scripting system lifecycle state.

#pragma once

#include "AnimationScriptAbi.h"
#include "Core/Export.h"
#include <cstddef>
#include <cstdint>

// The physics bridge deliberately uses fixed-width C records. Managed and
// NativeAOT callers copy these values; they never borrow a provider pointer,
// an STL container, or runtime-owned string storage.
inline constexpr std::uint32_t kNativePhysicsAbiVersion = 1U;
inline constexpr std::uint32_t kNativePhysicsDiagnosticBytes = 192U;
inline constexpr std::uint32_t kNativePhysicsLayerNameBytes = 64U;
inline constexpr std::uint32_t kNativePhysicsCollisionLayerCount = 32U;
inline constexpr std::uint32_t kNativeGraphicsAbiVersion = 1U;
inline constexpr std::uint32_t kNativeGraphicsSettingsAbiVersion = 2U;
inline constexpr std::uint32_t kNativeRuntimeAbiVersion = 1U;
inline constexpr std::uint32_t kNativeRuntimeDiagnosticBytes = 192U;
inline constexpr std::uint32_t kNativeInputKeyCapacity = 128U;
inline constexpr std::uint32_t kNativeInputMouseButtonCapacity = 8U;
inline constexpr std::uint32_t kNativeAudioAbiVersion = 2U;
inline constexpr std::uint32_t kNativeAudioDiagnosticBytes = 192U;
// Navigation records use their own ABI version so gameplay route data can grow
// independently of audio, physics, and the generic runtime dispatcher.
inline constexpr std::uint32_t kNativeNavigationAbiVersion = 2U;
inline constexpr std::uint32_t kNativeNavigationDiagnosticBytes = 192U;
// Optional NavigationAgent commands have an additive ABI. Keep direct route
// packets on v2 so existing scripts never reinterpret their frozen layouts.
inline constexpr std::uint32_t kNativeNavigationAgentAbiVersion = 1U;
// Locomotion uses a separately versioned, strictly sized record envelope.
inline constexpr std::uint32_t kNativeLocomotionAbiVersion = 1U;

#pragma pack(push, 8)
struct NativePhysicsAbiHeader { std::uint32_t abiVersion; std::uint32_t structSize; };
struct NativePhysicsUuid { std::uint64_t first; std::uint64_t second; };
struct NativePhysicsWorldHandle { std::uint64_t worldId; std::uint32_t worldGeneration; std::uint32_t reserved; };
struct NativePhysicsHandle { NativePhysicsWorldHandle world; std::uint32_t slotIndex; std::uint32_t slotGeneration; };
struct NativePhysicsQueryHandle { NativePhysicsWorldHandle world; std::uint32_t resultSlot; std::uint32_t resultGeneration; std::uint64_t submittedTick; std::uint64_t expiryTick; };
struct NativePhysicsVector3 { float x; float y; float z; };
struct NativePhysicsQuaternion { float x; float y; float z; float w; };
struct NativePhysicsPose { NativePhysicsVector3 position; NativePhysicsQuaternion rotation; };

enum class NativePhysicsStatus : std::uint32_t {
	Success = 0U, Accepted, InvalidArgument, InvalidState, StaleTarget,
	LimitExceeded, Conflict, Cancelled, Expired, ProviderFailure, VersionMismatch
};

enum class NativePhysicsBodyCommandKind : std::uint32_t {
	Force = 0U, Acceleration, Impulse, PointImpulse, VelocityChange,
	SetVelocity, Teleport, KinematicTarget, Wake, Sleep
};

enum class NativePhysicsCharacterCommandKind : std::uint32_t { Move = 0U, Jump, Resize, Teleport, RefreshConfiguration };
enum class NativePhysicsQueryKind : std::uint32_t { RayCast = 0U, ShapeCast, Overlap, Point };

struct NativePhysicsIdentity {
	NativePhysicsUuid objectId;
	std::uint32_t objectGeneration;
	std::uint32_t componentGeneration;
	NativePhysicsUuid recordId;
	std::uint32_t recordGeneration;
	std::uint32_t bindingGeneration;
};

struct NativePhysicsBodyCommandRequest {
	NativePhysicsAbiHeader header;
	NativePhysicsHandle body;
	NativePhysicsIdentity identity;
	NativePhysicsBodyCommandKind kind;
	std::uint32_t reserved;
	NativePhysicsVector3 value;
	NativePhysicsVector3 point;
	NativePhysicsPose pose;
	NativePhysicsVector3 angularValue;
	float duration;
	std::uint64_t effectiveTick;
	std::uint64_t producerId;
	std::uint64_t producerSequence;
	std::uint64_t correlationId;
};

struct NativePhysicsCharacterCommandRequest {
	NativePhysicsAbiHeader header;
	NativePhysicsHandle character;
	NativePhysicsIdentity identity;
	NativePhysicsCharacterCommandKind kind;
	std::uint32_t reserved;
	NativePhysicsVector3 desiredVelocity;
	NativePhysicsPose pose;
	float scalar;
	std::uint64_t effectiveTick;
	std::uint64_t producerId;
	std::uint64_t producerSequence;
	std::uint64_t correlationId;
};

struct NativePhysicsCommandReceipt {
	NativePhysicsAbiHeader header;
	NativePhysicsStatus status;
	std::uint32_t reserved;
	std::uint64_t commandId;
	std::uint64_t effectiveTick;
	std::uint64_t correlationId;
	char diagnostic[kNativePhysicsDiagnosticBytes];
};

struct NativePhysicsQueryRequest {
	NativePhysicsAbiHeader header;
	NativePhysicsWorldHandle world;
	NativePhysicsQueryKind kind;
	std::uint32_t hitMode;
	NativePhysicsPose pose;
	NativePhysicsVector3 direction;
	NativePhysicsVector3 shapeExtent;
	float distance;
	std::uint32_t maximumHits;
	std::uint32_t collisionMask;
	std::uint32_t bodyTypeMask;
	std::uint8_t includeSensors;
	std::uint8_t reserved[7];
	std::uint64_t submittedTick;
	std::uint64_t expiryTick;
	std::uint64_t correlationId;
};

struct NativePhysicsQueryReceipt {
	NativePhysicsAbiHeader header;
	NativePhysicsStatus status;
	std::uint32_t reserved;
	NativePhysicsQueryHandle handle;
	std::uint64_t correlationId;
	char diagnostic[kNativePhysicsDiagnosticBytes];
};

struct NativePhysicsQueryResultInfo {
	NativePhysicsAbiHeader header;
	NativePhysicsStatus status;
	std::uint32_t hitCount;
	std::uint32_t truncated;
	std::uint64_t tick;
	std::uint64_t correlationId;
	char diagnostic[kNativePhysicsDiagnosticBytes];
};

struct NativePhysicsQueryHit {
	NativePhysicsHandle body;
	NativePhysicsUuid objectId;
	std::uint32_t objectGeneration;
	std::uint32_t componentGeneration;
	NativePhysicsUuid materialId;
	NativePhysicsVector3 position;
	NativePhysicsVector3 normal;
	float distance;
	float fraction;
	std::uint32_t subShapeKey;
	std::uint8_t collisionLayer;
	std::uint8_t motionType;
	std::uint8_t sensor;
	std::uint8_t reserved;
};

struct NativePhysicsBodyState { NativePhysicsAbiHeader header; NativePhysicsHandle body; NativePhysicsIdentity identity; NativePhysicsPose pose; NativePhysicsVector3 linearVelocity; NativePhysicsVector3 angularVelocity; std::uint64_t tick; std::uint8_t sleeping; std::uint8_t reserved[7]; };
struct NativePhysicsCharacterState { NativePhysicsAbiHeader header; NativePhysicsHandle character; NativePhysicsIdentity identity; NativePhysicsPose pose; NativePhysicsVector3 linearVelocity; NativePhysicsVector3 groundNormal; NativePhysicsVector3 supportVelocity; NativePhysicsHandle supportBody; std::uint64_t tick; std::uint32_t groundState; std::uint32_t contactCount; std::uint8_t supported; std::uint8_t reserved[7]; };

struct NativePhysicsEventSubscriptionRequest { NativePhysicsAbiHeader header; std::uint32_t categoryMask; std::uint32_t collisionLayerMask; std::uint8_t includeSensors; std::uint8_t includeContactDetails; std::uint8_t reserved[6]; };
struct NativePhysicsEventSubscription { NativePhysicsAbiHeader header; NativePhysicsStatus status; std::uint32_t generation; std::uint64_t id; char diagnostic[kNativePhysicsDiagnosticBytes]; };
struct NativePhysicsEvent { NativePhysicsAbiHeader header; std::uint32_t type; std::uint32_t hasSecondParticipant; NativePhysicsWorldHandle world; std::uint64_t tick; NativePhysicsIdentity first; NativePhysicsIdentity second; NativePhysicsVector3 point; NativePhysicsVector3 normal; NativePhysicsVector3 relativeVelocity; float penetration; float impulse; std::uint64_t correlationId; };
struct NativePhysicsSettingsSnapshot { NativePhysicsAbiHeader header; NativePhysicsStatus status; std::uint32_t settingsGeneration; NativePhysicsVector3 gravity; float fixedTimeStep; std::uint32_t maxSubsteps; std::uint32_t maxQueryBatchSize; std::uint32_t maxHitsPerQuery; std::uint32_t maxEventHistory; std::uint64_t worldId; std::uint32_t worldGeneration; std::uint32_t reserved; char diagnostic[kNativePhysicsDiagnosticBytes]; };

// Complete project/runtime physics policy. Layer names use bounded UTF-8 bytes
// so the managed bridge never borrows native strings or STL storage.
struct NativePhysicsCollisionLayer {
	std::uint32_t id;
	std::uint32_t broadPhaseGroup;
	std::uint32_t collisionMask;
	std::uint32_t enabled;
	char name[kNativePhysicsLayerNameBytes];
};

struct NativePhysicsSettingsRecord {
	NativePhysicsAbiHeader header;
	NativePhysicsStatus status;
	std::uint32_t settingsGeneration;
	NativePhysicsVector3 gravity;
	float fixedTimeStep;
	std::uint32_t maxSubsteps;
	float maxAccumulatedTime;
	std::uint32_t velocityIterations;
	std::uint32_t positionIterations;
	float maxCastDistance;
	float maxShapeExtent;
	std::uint32_t maxHitsPerQuery;
	std::uint32_t maxRequestsPerBatch;
	std::uint32_t retainedResultTicks;
	std::uint32_t debugVisualizationEnabled;
	std::uint32_t retainedDebugTicks;
	std::uint32_t maxDebugPrimitives;
	std::uint32_t transformPublicationChunkSize;
	std::uint32_t providerExtractionBatchSize;
	std::uint32_t parallelPreparationThreshold;
	std::uint32_t parallelExtractionThreshold;
	std::uint32_t aggregateDiagnosticsIntervalFrames;
	std::uint32_t continuousCollisionEnabled;
	std::uint64_t worldId;
	std::uint32_t worldGeneration;
	std::uint32_t reserved;
	NativePhysicsCollisionLayer layers[kNativePhysicsCollisionLayerCount];
	char diagnostic[kNativePhysicsDiagnosticBytes];
};
struct NativePhysicsIdentitySnapshot { NativePhysicsAbiHeader header; NativePhysicsStatus status; std::uint32_t reserved; NativePhysicsIdentity identity; char diagnostic[kNativePhysicsDiagnosticBytes]; };

// Collider authoring uses one flattened tagged record. Shape-specific fields
// remain present for every tag so managed code never has to marshal a C++
// variant or retain native storage across a scripting call.
struct NativePhysicsColliderRecord {
	NativePhysicsAbiHeader header;
	NativePhysicsUuid recordId;
	std::uint32_t recordVersion;
	std::uint32_t shapeKind;
	NativePhysicsVector3 localCenter;
	NativePhysicsQuaternion localRotation;
	NativePhysicsVector3 halfExtents;
	float radius;
	float height;
	float topRadius;
	float bottomRadius;
	NativePhysicsUuid colliderAssetId;
	NativePhysicsUuid materialId;
	std::uint32_t queryFlags;
	std::uint8_t collisionLayerId;
	std::uint8_t eventPolicy;
	std::uint8_t useDefaultMaterial;
	std::uint8_t isTrigger;
	std::uint8_t useLayerOverride;
	std::uint8_t enabled;
	std::uint8_t hasDebugColorOverride;
	std::uint8_t reserved;
	float debugRed;
	float debugGreen;
	float debugBlue;
	float debugAlpha;
};

struct NativePhysicsConstraintLimits { std::uint32_t enabled; float minimum; float maximum; };
struct NativePhysicsConstraintSpring { std::uint32_t enabled; float stiffness; float damping; };
struct NativePhysicsConstraintMotor { std::uint32_t mode; float targetPosition; float targetVelocity; float maximumForce; };
struct NativePhysicsConstraintAxisSettings {
	NativePhysicsConstraintLimits limits;
	NativePhysicsConstraintSpring spring;
	NativePhysicsConstraintMotor motor;
};

// Six-DOF axis settings are stored in translation XYZ, then rotation XYZ order.
// A fixed six-element array keeps the packet pointer-free and versionable.
struct NativePhysicsConstraintRecord {
	NativePhysicsAbiHeader header;
	NativePhysicsUuid recordId;
	std::uint32_t recordVersion;
	std::uint32_t kind;
	std::uint32_t firstEndpointKind;
	std::uint32_t secondEndpointKind;
	NativePhysicsUuid firstObjectId;
	NativePhysicsUuid secondObjectId;
	NativePhysicsPose firstFrame;
	NativePhysicsPose secondFrame;
	NativePhysicsVector3 firstAxis;
	NativePhysicsVector3 secondAxis;
	NativePhysicsConstraintLimits limits;
	NativePhysicsConstraintSpring spring;
	NativePhysicsConstraintMotor motor;
	NativePhysicsConstraintAxisSettings axisSettings[6];
	NativePhysicsUuid firstGearConstraintId;
	NativePhysicsUuid secondGearConstraintId;
	float gearRatio;
	float breakForce;
	float breakTorque;
	std::uint32_t resetGeneration;
	std::uint8_t collideConnected;
	std::uint8_t enabled;
	std::uint8_t reserved[6];
};
#pragma pack(pop)

// These assertions turn accidental ABI drift into a compile error. The managed
// mirrors use the same Pack=8 layout, so pointer-free identity packets remain
// safe to copy between a NativeAOT game and the engine DLL.
static_assert(sizeof(NativePhysicsAbiHeader) == 8U);
static_assert(sizeof(NativePhysicsUuid) == 16U);
static_assert(sizeof(NativePhysicsWorldHandle) == 16U);
static_assert(offsetof(NativePhysicsBodyCommandRequest, header) == 0U);
static_assert(offsetof(NativePhysicsCharacterCommandRequest, header) == 0U);
static_assert(offsetof(NativePhysicsQueryRequest, header) == 0U);
static_assert(sizeof(NativePhysicsColliderRecord) == 152U);
static_assert(sizeof(NativePhysicsConstraintAxisSettings) == 40U);
static_assert(sizeof(NativePhysicsConstraintRecord) == 488U);
static_assert(sizeof(NativePhysicsCollisionLayer) == 80U);
static_assert(sizeof(NativePhysicsSettingsRecord) == 2872U);
static_assert(offsetof(NativePhysicsColliderRecord, header) == 0U);
static_assert(offsetof(NativePhysicsConstraintRecord, header) == 0U);

// Graphics settings cross the managed boundary as an explicitly flattened,
// pointer-free record. It is intentionally separate from the native renderer
// structure so adding an internal field cannot silently overrun a C# buffer.
#pragma pack(push, 8)
struct NativeGraphicsAbiHeader { std::uint32_t abiVersion; std::uint32_t structSize; };

enum class NativeGraphicsStatus : std::uint32_t
{
	Success = 0U,
	Accepted = 1U,
	InvalidArgument = 2U,
	VersionMismatch = 3U,
	InvalidPreset = 4U
};

struct NativeGraphicsRenderSettings
{
	NativeGraphicsAbiHeader header;
	std::uint32_t shadowResolution;
	std::uint32_t shadowFilteringSize;
	std::uint32_t maxUploadedLights;
	std::uint32_t maxDynamicLights;
	std::uint32_t maxShadowLights;
	std::uint32_t maxAreaLights;
	std::uint32_t enableLTC;
	std::uint32_t enableIBL;
	float indirectStrength;
	float ambientOcclusionStrength;
	std::uint32_t ambientOcclusionQuality;
	std::uint32_t anisotropicFiltering;
	std::uint32_t variableRateShading;
	std::uint32_t validationEnabled;
	std::uint32_t debugEnabled;
	float virtualGeometryLodErrorScale;
	std::uint32_t virtualGeometryMaxLodDrop;
	std::uint32_t virtualGeometryHiZOcclusionEnabled;
	std::uint32_t virtualGeometryHiZSelfOcclusionGuardEnabled;
	std::uint32_t virtualGeometryHiZNearPlaneGuardEnabled;
	std::uint32_t virtualGeometryHiZThinGeometryGuardEnabled;
	std::uint32_t virtualGeometryDebugVisualizationMode;
	std::uint64_t virtualGeometryBudgetBytes;
	float virtualGeometryPreloadBias;
	float virtualGeometryLodTransitionHysteresisPixels;
	std::uint32_t virtualGeometryLodTransitionStableFrames;
	std::uint32_t reserved;
};
#pragma pack(pop)

static_assert(sizeof(NativeGraphicsAbiHeader) == 8U);
static_assert(sizeof(NativeGraphicsRenderSettings) == 120U);
static_assert(offsetof(NativeGraphicsRenderSettings, header) == 0U);
static_assert(offsetof(NativeGraphicsRenderSettings, virtualGeometryBudgetBytes) == 96U);

// Expanded settings are additive. A complete request owns a copied target and
// bounded value lanes. Text spans index the caller's separate UTF-8 buffer,
// which is copied during the call along with the value records.
enum class NativeGraphicsSettingsStatus : std::uint32_t
{
	Success = 0U,
	Accepted = 1U,
	InvalidArgument = 2U,
	VersionMismatch = 3U,
	BufferTooSmall = 4U,
	Unavailable = 5U,
	Rejected = 6U
};

#pragma pack(push, 8)
struct NativeGraphicsSettingsTargetPacket
{
	std::uint32_t scope;
	std::uint32_t flags;
	std::uint8_t cameraId[16];
	std::uint64_t sceneGeneration;
	std::uint64_t objectLifetimeGeneration;
	std::uint64_t componentGeneration;
	std::uint64_t bindingGeneration;
	std::uint32_t viewType;
	std::uint32_t outputKind;
	std::uint32_t outputId;
	std::uint32_t reserved;
	std::uint64_t viewLifetimeGeneration;
};

struct NativeGraphicsSettingsValuePacket
{
	std::uint32_t settingId;
	std::uint32_t valueKind;
	std::uint64_t scalarBits;
	std::uint8_t assetId[16];
	std::uint32_t textOffset;
	std::uint32_t textLength;
};

struct NativeGraphicsSettingsRequestPacket
{
	NativeGraphicsAbiHeader header;
	std::uint32_t operation;
	std::uint32_t valueCount;
	std::uint32_t textBytes;
	std::uint32_t preset;
	std::uint64_t expectedRevision;
	NativeGraphicsSettingsTargetPacket target;
};

struct NativeGraphicsSettingsReceiptPacket
{
	NativeGraphicsAbiHeader header;
	std::uint32_t state;
	std::uint32_t activation;
	std::uint32_t reason;
	std::uint32_t affectedCount;
	std::uint32_t detailBytes;
	std::uint32_t reserved;
	std::uint64_t requestId;
	std::uint64_t sequence;
	std::uint64_t requestedRevision;
	std::uint64_t effectiveRevision;
	std::uint64_t appliedFrameId;
};
#pragma pack(pop)

static_assert(sizeof(NativeGraphicsSettingsTargetPacket) == 80U);
static_assert(sizeof(NativeGraphicsSettingsValuePacket) == 40U);
static_assert(sizeof(NativeGraphicsSettingsRequestPacket) == 112U);
static_assert(sizeof(NativeGraphicsSettingsReceiptPacket) == 72U);
static_assert(offsetof(NativeGraphicsSettingsRequestPacket, target) == 32U);
static_assert(offsetof(NativeGraphicsSettingsReceiptPacket, requestId) == 32U);

// Non-physics runtime services share a small versioned ABI. These packets are
// copied snapshots or queued requests and contain no native pointers.
#pragma pack(push, 8)
struct NativeRuntimeAbiHeader { std::uint32_t abiVersion; std::uint32_t structSize; };

// Managed world coordinates mirror the fixed-layout canonical scene values.
// Cells remain exact signed integers while bounded offsets retain local detail.
struct NativeWorldCell { std::int64_t x; std::int64_t y; std::int64_t z; };
struct NativeWorldPosition { NativeWorldCell cell; double offsetX; double offsetY; double offsetZ; };
struct NativeWorldDelta { NativeWorldCell cellDelta; double offsetX; double offsetY; double offsetZ; };
struct NativeWorldQuaternion { float x; float y; float z; float w; };
struct NativeWorldScale { float x; float y; float z; };
struct NativeWorldPose {
	NativeWorldPosition position;
	NativeWorldQuaternion rotation;
	NativeWorldScale scale;
	std::uint64_t transformRevision;
	std::uint64_t coordinateFrameRevision;
};

enum class NativeRuntimeStatus : std::uint32_t
{
	Success = 0U,
	Accepted = 1U,
	InvalidArgument = 2U,
	InvalidState = 3U,
	NotFound = 4U,
	Conflict = 5U,
	VersionMismatch = 6U
};

// Less frequently used runtime services share one exported dispatcher. This
// avoids one Windows import-library archive member per managed helper.
enum class NativeRuntimeOperation : std::uint32_t
{
	ObjectGetParent = 0U,
	ObjectSetParent = 1U,
	ObjectCopyChildren = 2U,
	ObjectCopyAll = 3U,
	ObjectCopyWithTag = 4U,
	InputReadSnapshot = 5U,
	InputSetMousePosition = 6U,
	TimeReadSnapshot = 7U,
	TimeSetScale = 8U,
	SceneGetActive = 9U,
	SceneGetLoaded = 10U,
	SceneInstantiatePrefab = 11U,
	SceneUnloadAll = 12U,
	SceneReadRenderSettings = 13U,
	SceneSubmitRenderSettings = 14U,
	ResourceReadStatus = 15U,
	ResourceRequestRelease = 16U,
	PhysicsReadSettings = 17U,
	PhysicsSubmitSettings = 18U,
	// New v1 operations append instead of shifting existing values so an older
	// managed assembly can never reinterpret a valid dispatcher request.
	ObjectRequestCreate = 19U,
	ObjectResolveStableId = 20U,
	SceneRequestLoad = 21U,
	SceneRequestLoadPrefab = 22U,
	SceneRequestSetActive = 23U
};

struct NativeRuntimeRequest
{
	NativeRuntimeAbiHeader header;
	NativeRuntimeOperation operation;
	std::uint32_t reserved = 0U;
	std::uint32_t objectId = 0U;
	std::uint32_t secondaryId = 0U;
	std::uint32_t assetType = 0U;
	std::uint32_t capacity = 0U;
	void* output = nullptr;
	std::uint32_t* requiredCount = nullptr;
	const char* text = nullptr;
	double x = 0.0;
	double y = 0.0;
	float scalar = 0.0F;
	std::uint32_t reserved2 = 0U;
};

struct NativeObjectCreationReceipt
{
	NativeRuntimeAbiHeader header;
	NativeRuntimeStatus status;
	std::uint32_t reserved = 0U;
	// UUIDs currently serialize as 32 hexadecimal characters. Extra capacity
	// keeps the v1 packet safe if separators are introduced later.
	char stableId[40]{};
};

struct NativeInputSnapshot
{
	NativeRuntimeAbiHeader header;
	NativeRuntimeStatus status;
	std::uint32_t keyCount;
	std::uint32_t mouseButtonCount;
	std::uint32_t workerReadable;
	std::uint64_t frameRevision;
	double cursorX;
	double cursorY;
	double scrollX;
	double scrollY;
	std::uint8_t keyStates[kNativeInputKeyCapacity];
	std::uint8_t mouseButtonStates[kNativeInputMouseButtonCapacity];
	std::uint8_t mousePressedThisFrame[kNativeInputMouseButtonCapacity];
	char diagnostic[kNativeRuntimeDiagnosticBytes];
};

struct NativeTimeSnapshot
{
	NativeRuntimeAbiHeader header;
	NativeRuntimeStatus status;
	std::uint32_t reserved;
	float deltaTime;
	float unscaledDeltaTime;
	float fixedDeltaTime;
	float timeScale;
	double elapsedTime;
	double unscaledElapsedTime;
	std::uint64_t frameCount;
};

struct NativeSceneRenderSettings
{
	NativeRuntimeAbiHeader header;
	NativeRuntimeStatus status;
	std::uint32_t reserved;
	float indirectStrength;
	float ambientOcclusionStrength;
	std::uint32_t ambientOcclusionQuality;
	std::uint32_t reserved2;
	std::uint64_t generation;
};

struct NativeResourceStreamingStatus
{
	NativeRuntimeAbiHeader header;
	NativeRuntimeStatus status;
	std::uint32_t assetType;
	std::uint32_t payloadState;
	std::uint32_t resident;
	std::uint64_t cpuBytes;
	std::uint64_t gpuBytes;
	std::uint64_t generation;
	char diagnostic[kNativeRuntimeDiagnosticBytes];
};
#pragma pack(pop)

static_assert(sizeof(NativeRuntimeAbiHeader) == 8U);
static_assert(sizeof(NativeRuntimeRequest) == 80U);
static_assert(sizeof(NativeObjectCreationReceipt) == 56U);
static_assert(static_cast<std::uint32_t>(NativeRuntimeOperation::PhysicsSubmitSettings) == 18U);
static_assert(static_cast<std::uint32_t>(NativeRuntimeOperation::ObjectRequestCreate) == 19U);
static_assert(static_cast<std::uint32_t>(NativeRuntimeOperation::SceneRequestSetActive) == 23U);
static_assert(offsetof(NativeInputSnapshot, header) == 0U);
static_assert(offsetof(NativeTimeSnapshot, header) == 0U);
static_assert(offsetof(NativeSceneRenderSettings, header) == 0U);
static_assert(offsetof(NativeResourceStreamingStatus, header) == 0U);

// Audio ABI v2 retains full attachment lifetimes and engine-owned playback IDs.
// Fixed Pack8 records contain copied values only; provider ABI remains separate.
#pragma pack(push, 8)
struct NativeAudioAbiHeader { std::uint32_t abiVersion; std::uint32_t structSize; };
enum class NativeAudioStatus : std::uint32_t {
	Success = 0u, Queued, Accepted, NotFound, StaleTarget,
	InvalidArgument, LimitExceeded, ProviderFailure, VersionMismatch
};
enum class NativeAudioCommandKind : std::uint32_t { Play = 0u, Pause, Resume, Stop };
enum class NativeAudioTargetMode : std::uint32_t { ExactInstance = 0u, BindCurrentAtAdmission = 1u };
struct NativeAudioSourceTarget {
	NativePhysicsUuid objectId;
	std::uint64_t sceneGeneration;
	std::uint64_t objectGeneration;
	std::uint64_t componentGeneration;
};
struct NativeAudioSourceBinding {
	NativeAudioAbiHeader header;
	NativeAudioStatus status;
	std::uint32_t objectEntity;
	NativeAudioSourceTarget target;
};
struct NativeAudioCommandRequest {
	NativeAudioAbiHeader header;
	NativeAudioCommandKind kind;
	NativeAudioTargetMode targetMode;
	NativeAudioSourceTarget target;
	std::uint64_t playbackGeneration;
	std::uint64_t requestedFrame;
	std::uint64_t producerId;
	std::uint64_t correlationId;
	std::uint64_t idempotencyKey;
};
struct NativeAudioCommandReceipt {
	NativeAudioAbiHeader header;
	NativeAudioStatus status;
	std::uint32_t rejection;
	std::uint64_t batchSequence;
	std::uint64_t requestedFrame;
	std::uint64_t correlationId;
	std::uint64_t resolvedPlaybackGeneration;
	char diagnostic[kNativeAudioDiagnosticBytes];
};
struct NativeAudioPlaybackState {
	NativeAudioAbiHeader header;
	NativeAudioStatus status;
	std::uint32_t state;
	std::uint64_t playbackGeneration;
	std::uint32_t audible;
	std::uint32_t reserved;
	std::uint64_t frame;
	std::uint64_t logicalFrame;
	float gain;
	float pitch;
};
struct NativeAudioMixState {
	NativeAudioAbiHeader header;
	NativeAudioStatus status;
	std::uint32_t muted;
	std::uint64_t generation;
	float volume;
	std::uint32_t reserved;
};
#pragma pack(pop)
static_assert(sizeof(NativeAudioSourceTarget) == 40u && sizeof(NativeAudioSourceBinding) == 56u);
static_assert(sizeof(NativeAudioCommandRequest) == 96u && sizeof(NativeAudioCommandReceipt) == 240u);
static_assert(sizeof(NativeAudioPlaybackState) == 56u && sizeof(NativeAudioMixState) == 32u);
static_assert(offsetof(NativeAudioSourceBinding, header) == 0u && offsetof(NativeAudioSourceBinding, target) == 16u);
static_assert(offsetof(NativeAudioCommandRequest, header) == 0u && offsetof(NativeAudioCommandRequest, target) == 16u
	&& offsetof(NativeAudioCommandRequest, playbackGeneration) == 56u);
static_assert(offsetof(NativeAudioCommandReceipt, header) == 0u && offsetof(NativeAudioCommandReceipt, diagnostic) == 48u);
static_assert(offsetof(NativeAudioPlaybackState, header) == 0u && offsetof(NativeAudioPlaybackState, playbackGeneration) == 16u);
static_assert(offsetof(NativeAudioMixState, header) == 0u);

// Navigation ABI v2 carries only fixed-width, copied engine values. In
// particular, provider objects, STL containers, bool fields, and borrowed route
// memory never cross this boundary into managed or NativeAOT callers.
#pragma pack(push, 8)
struct NativeNavigationAbiHeader { std::uint32_t abiVersion; std::uint32_t structSize; };
struct NativeNavigationWorldHandle { std::uint64_t worldId; std::uint64_t worldGeneration; };
struct NativeNavigationOwnerHandle {
	NativeNavigationWorldHandle world;
	std::uint64_t ownerId;
	std::uint64_t ownerGeneration;
};
struct NativeNavigationRequestHandle {
	NativeNavigationOwnerHandle owner;
	std::uint32_t slotIndex;
	std::uint32_t reserved;
	std::uint64_t slotGeneration;
};
struct NativeNavigationRouteHandle {
	NativeNavigationOwnerHandle owner;
	std::uint32_t slotIndex;
	std::uint32_t reserved;
	std::uint64_t slotGeneration;
};
struct NativeNavigationLocation {
	NativeNavigationWorldHandle world;
	std::int64_t cellX;
	std::int64_t cellY;
	std::int64_t cellZ;
	double offsetX;
	double offsetY;
	double offsetZ;
};
struct NativeNavigationProfile {
	double radiusMetres;
	double heightMetres;
	double stepHeightMetres;
	double maxSlopeDegrees;
	double clearanceMarginMetres;
	double horizontalResolutionMetres;
	double verticalResolutionMetres;
	std::uint32_t excludedAreasMask;
	std::uint32_t reserved;
	double areaPenalties[32];
};

enum class NativeNavigationStatus : std::uint32_t {
	Success = 0U,
	Accepted,
	InvalidArgument,
	InvalidOwner,
	StaleTarget,
	Expired,
	LimitExceeded,
	Unavailable,
	Unsupported,
	VersionMismatch,
	Failed
};

// Object requests contain entity values only at the immediate ABI boundary.
// ScriptGlue resolves each one to a UUID and NavigationSystem copies the UUID,
// lifetime, canonical pose, profile, and policy before any worker can run.
struct NativeNavigationObjectToLocationRequest {
	NativeNavigationAbiHeader header;
	std::uint32_t sourceObjectEntity;
	std::uint32_t routePolicy;
	NativeNavigationProfile profile;
	NativeNavigationLocation destination;
	std::uint64_t replacementKey;
	std::uint64_t correlationId;
};
struct NativeNavigationObjectToObjectRequest {
	NativeNavigationAbiHeader header;
	std::uint32_t sourceObjectEntity;
	std::uint32_t targetObjectEntity;
	NativeNavigationProfile profile;
	std::uint32_t routePolicy;
	std::uint32_t reserved;
	std::uint64_t replacementKey;
	std::uint64_t correlationId;
};
struct NativeNavigationSubmitReceipt {
	NativeNavigationAbiHeader header;
	NativeNavigationStatus status;
	std::uint32_t reserved;
	NativeNavigationRequestHandle request;
	std::uint64_t correlationId;
	char diagnostic[kNativeNavigationDiagnosticBytes];
};
struct NativeNavigationRequestSnapshot {
	NativeNavigationAbiHeader header;
	NativeNavigationStatus status;
	std::uint32_t lifecycle;
	std::uint32_t outcome;
	std::uint32_t reason;
	NativeNavigationRequestHandle request;
	NativeNavigationRouteHandle route;
	std::uint64_t intentGeneration;
	NativeNavigationLocation start;
	NativeNavigationLocation destination;
	std::uint64_t createdTick;
	std::uint64_t expiryTick;
};
struct NativeNavigationRoutePoint {
	NativeNavigationAbiHeader header;
	NativeNavigationLocation location;
};
struct NativeNavigationBufferInfo {
	NativeNavigationAbiHeader header;
	NativeNavigationStatus status;
	std::uint32_t requiredCount;
	std::uint32_t copiedCount;
	// Invalidation readers must discard cached owner state when the bounded
	// ledger has overwritten records newer than their requested cursor.
	std::uint32_t overflowed;
	std::uint64_t pinnedGeneration;
};
struct NativeNavigationRouteValidationRequest {
	NativeNavigationAbiHeader header;
	NativeNavigationRouteHandle route;
};
struct NativeNavigationRouteValidationResult {
	NativeNavigationAbiHeader header;
	NativeNavigationStatus status;
	std::uint32_t usable;
	std::uint32_t outcome;
	std::uint32_t reason;
};
struct NativeNavigationCancellationRequest {
	NativeNavigationAbiHeader header;
	NativeNavigationRequestHandle request;
};
struct NativeNavigationInvalidationCursor {
	NativeNavigationAbiHeader header;
	NativeNavigationOwnerHandle owner;
	std::uint64_t cursor;
};
struct NativeNavigationInvalidationRecord {
	NativeNavigationAbiHeader header;
	NativeNavigationOwnerHandle owner;
	NativeNavigationRouteHandle route;
	std::uint32_t reason;
	std::uint32_t outcome;
	std::uint64_t sourceRevision;
	std::uint64_t observationGeneration;
};

// NavigationAgent v1 exchanges copied attachment identities and advisory
// guidance only. Entity integers are resolved through a protected immutable
// binding snapshot before commands enter the bounded native queue.
struct NativeNavigationAgentObjectIdentity {
	std::uint64_t objectIdLow;
	std::uint64_t objectIdHigh;
	std::uint64_t lifetimeGeneration;
};
struct NativeNavigationAgentIdentity {
	NativeNavigationWorldHandle world;
	NativeNavigationAgentObjectIdentity object;
	std::uint64_t attachmentGeneration;
	std::uint32_t runtimeSlot;
	std::uint32_t reserved;
	std::uint64_t runtimeSlotGeneration;
};
enum class NativeNavigationAgentCommandKind : std::uint32_t {
	SetLocationDestination = 0U,
	SetObjectDestination = 1U,
	Stop = 2U
};
struct NativeNavigationAgentResolveRequest {
	NativeNavigationAbiHeader header;
	std::uint32_t ownerObjectEntity;
	std::uint32_t reserved;
};
struct NativeNavigationAgentIdentitySnapshot {
	NativeNavigationAbiHeader header;
	NativeNavigationStatus status;
	std::uint32_t reserved;
	NativeNavigationAgentIdentity identity;
};
struct NativeNavigationAgentCommand {
	NativeNavigationAbiHeader header;
	NativeNavigationAgentIdentity identity;
	NativeNavigationAgentCommandKind kind;
	std::uint32_t targetObjectEntity;
	NativeNavigationLocation location;
	std::uint64_t expectedConfigurationRevision;
	std::uint64_t expectedIntentSequence;
	std::uint64_t producerOrderingToken;
	std::uint64_t correlationId;
};
struct NativeNavigationAgentCommandReceipt {
	NativeNavigationAbiHeader header;
	NativeNavigationStatus status;
	std::uint32_t receiptState;
	NativeNavigationAgentIdentity identity;
	std::uint32_t outcome;
	std::uint32_t reason;
	std::uint64_t correlationId;
	std::uint64_t admittedSequence;
};
struct NativeNavigationAgentReceiptQuery {
	NativeNavigationAbiHeader header;
	NativeNavigationAgentIdentity identity;
	std::uint64_t correlationId;
};
struct NativeNavigationAgentStatusQuery {
	NativeNavigationAbiHeader header;
	NativeNavigationAgentIdentity identity;
};
struct NativeNavigationAgentStatusSnapshot {
	NativeNavigationAbiHeader header;
	NativeNavigationStatus status;
	std::uint32_t state;
	std::uint32_t outcome;
	std::uint32_t reason;
	std::uint64_t configurationRevision;
	std::uint64_t intentSequence;
	std::uint64_t publicationRevision;
};
struct NativeNavigationAgentGuidanceQuery {
	NativeNavigationAbiHeader header;
	NativeNavigationAgentIdentity identity;
};
struct NativeNavigationAgentGuidanceSnapshot {
	NativeNavigationAbiHeader header;
	NativeNavigationStatus status;
	std::uint32_t state;
	std::uint32_t outcome;
	std::uint32_t reason;
	std::uint64_t configurationRevision;
	std::uint64_t intentSequence;
	std::uint64_t publicationGeneration;
	std::uint64_t routeGeneration;
	std::uint64_t sceneGeneration;
	std::uint64_t sourceTransformRevision;
	std::uint64_t destinationTransformRevision;
	std::uint64_t terrainPublicationGeneration;
	std::uint64_t worldPublicationGeneration;
	std::uint64_t sourceIndexRevision;
	NativeNavigationLocation nextWaypoint;
	double directionX;
	double directionY;
	double directionZ;
	double remainingDistanceMetres;
	std::uint32_t usable;
	std::uint32_t reserved;
	std::uint32_t destinationKind;
	std::uint32_t destinationReserved;
	NativeNavigationLocation destinationLocation;
	NativeNavigationAgentObjectIdentity destinationObject;
};

// Locomotion v1 passes only copied values. Each record, including nested
// handles, carries its exact kind and size so malformed batches can be rejected
// before any member is queued or any physical authority is changed.
enum class NativeLocomotionRecordKind : std::uint16_t {
	Handle = 1U, ResolveRequest, ResolveResult, CommandBatch, Command,
	ReceiptQuery, Receipt, ObservationQuery, Observation, BufferInfo
};
struct NativeLocomotionAbiHeader {
	std::uint32_t abiVersion;
	std::uint32_t structSize;
	NativeLocomotionRecordKind recordKind;
	std::uint16_t reserved0;
	std::uint32_t reserved1;
};
enum class NativeLocomotionStatus : std::uint32_t {
	Success = 0U, Queued, InvalidArgument, VersionMismatch, NotPlaying,
	NotReady, MissingBinding, StaleHandle, StaleConfiguration,
	OwnershipConflict, UnsupportedController, UnsupportedFrame,
	AnimationUnavailable, CapacityExceeded, ExpiredReceipt,
	SequenceConflict, BufferTooSmall, ProviderFailure
};
enum class NativeLocomotionCommandKind : std::uint32_t {
	Acquire = 0U, SetIntent, FollowNavigation, Stop, SetMode, Transfer, Release
};
enum class NativeLocomotionReceiptState : std::uint32_t {
	Queued = 0U, Applied, Adjusted, Rejected, Expired
};
enum class NativeLocomotionReason : std::uint32_t {
	None = 0U, InvalidArgument, StaleHandle, StaleConfiguration,
	OwnershipConflict, UnsupportedController, UnsupportedFrame,
	MissingBinding, AnimationUnavailable, CapacityExceeded, NotPlaying,
	ExpiredReceipt, SequenceConflict, Stopped, Revoked, ExternalExclusive
};
enum class NativeLocomotionMotionMode : std::uint32_t { Velocity = 0U, RootMotion = 1U };
enum class NativeLocomotionAuthorityState : std::uint32_t {
	Idle = 0U, Controlled, Stopped, Suspended
};
enum class NativeLocomotionIntentKind : std::uint32_t { Player = 0U, Script, Navigation };
enum class NativeLocomotionDirectionSpace : std::uint32_t { World = 0U, ControllerLocal };
enum class NativeLocomotionIntentLifetime : std::uint32_t { OneUpdate = 0U, UntilStopped };

struct NativeLocomotionHandle {
	NativeLocomotionAbiHeader header;
	std::uint64_t sceneLifetime;
	NativePhysicsUuid objectId;
	std::uint64_t objectGeneration;
	std::uint64_t attachmentGeneration;
	std::uint32_t slotIndex;
	std::uint32_t slotGeneration;
};
struct NativeLocomotionResolveRequest {
	NativeLocomotionAbiHeader header;
	NativePhysicsUuid objectId;
};
struct NativeLocomotionResolveResult {
	NativeLocomotionAbiHeader header;
	NativeLocomotionStatus status;
	NativeLocomotionReason bindingReason;
	NativeLocomotionHandle handle;
	std::uint64_t configurationRevision;
	std::uint64_t authorityEpoch;
};
struct NativeLocomotionCommandBatch {
	NativeLocomotionAbiHeader header;
	std::uint32_t commandCount;
	std::uint32_t reserved;
};
struct NativeLocomotionCommand {
	NativeLocomotionAbiHeader header;
	NativeLocomotionHandle handle;
	NativeLocomotionCommandKind kind;
	NativeLocomotionIntentKind intentKind;
	NativeLocomotionDirectionSpace directionSpace;
	NativeLocomotionIntentLifetime lifetime;
	NativeLocomotionMotionMode mode;
	std::uint32_t reserved;
	std::uint64_t expectedAuthorityEpoch;
	std::uint64_t expectedConfigurationRevision;
	std::uint64_t ownerToken;
	std::uint64_t producerId;
	std::uint64_t sequence;
	std::uint64_t correlationId;
	double directionX;
	double directionY;
	double directionZ;
	double requestedSpeed;
	std::uint64_t transferProducerId;
};
struct NativeLocomotionReceiptQuery {
	NativeLocomotionAbiHeader header;
	NativeLocomotionHandle handle;
	std::uint64_t producerId;
	std::uint64_t sequence;
	std::uint64_t correlationId;
};
struct NativeLocomotionReceipt {
	NativeLocomotionAbiHeader header;
	NativeLocomotionHandle handle;
	std::uint64_t producerId;
	std::uint64_t sequence;
	std::uint64_t correlationId;
	NativeLocomotionReceiptState state;
	NativeLocomotionReason reason;
	std::uint64_t acceptedUpdateEpoch;
	std::uint64_t authorityEpoch;
	std::uint64_t ownerToken;
};
struct NativeLocomotionObservationQuery {
	NativeLocomotionAbiHeader header;
	NativeLocomotionHandle handle;
};
struct NativeLocomotionObservation {
	NativeLocomotionAbiHeader header;
	NativeLocomotionHandle handle;
	NativeLocomotionAuthorityState authorityState;
	NativeLocomotionMotionMode motionMode;
	NativeLocomotionIntentKind intentKind;
	NativeLocomotionReason suspendedReason;
	NativeLocomotionReason bindingReason;
	NativeLocomotionReason navigationReason;
	std::uint32_t navigationState;
	std::uint32_t navigationOutcome;
	std::uint32_t navigationAgentReason;
	std::uint32_t navigationCompatibilityField;
	NativeLocomotionReason animationReason;
	std::uint32_t animationParameterField;
	std::uint32_t animationParameterError;
	std::uint8_t grounded;
	std::uint8_t motionHistoryAvailable;
	std::uint16_t reserved0;
	std::uint64_t ownerToken;
	std::uint64_t ownerProducerId;
	std::uint64_t authorityEpoch;
	std::uint64_t configurationRevision;
	std::uint64_t acceptedSequence;
	std::uint64_t physicalTick;
	std::uint64_t publicationEpoch;
	std::uint64_t frameId;
	std::uint32_t frameGeneration;
	std::uint32_t reserved1;
	double desiredVelocityX;
	double desiredVelocityY;
	double desiredVelocityZ;
	double observedPlanarSpeed;
	double observedLocalDirectionX;
	double observedLocalDirectionY;
	double observedLocalDirectionZ;
	double navigationControllerValue;
	double navigationProfileValue;
	double observationDurationSeconds;
	double remainingRouteDistanceMetres;
	double requestedTranslationX;
	double requestedTranslationY;
	double requestedTranslationZ;
	double realizedTranslationX;
	double realizedTranslationY;
	double realizedTranslationZ;
	double requestedYawRadians;
	double realizedYawRadians;
};
struct NativeLocomotionBufferInfo {
	NativeLocomotionAbiHeader header;
	NativeLocomotionStatus status;
	std::uint32_t requiredCount;
	std::uint32_t writtenCount;
	std::uint32_t capacity;
	std::uint64_t publicationEpoch;
};
#pragma pack(pop)

static_assert(sizeof(NativeLocomotionAbiHeader) == 16U);
static_assert(sizeof(NativeLocomotionHandle) == 64U);
static_assert(sizeof(NativeLocomotionResolveRequest) == 32U);
static_assert(sizeof(NativeLocomotionResolveResult) == 104U);
static_assert(sizeof(NativeLocomotionCommandBatch) == 24U);
static_assert(sizeof(NativeLocomotionCommand) == 192U);
static_assert(sizeof(NativeLocomotionReceiptQuery) == 104U);
static_assert(sizeof(NativeLocomotionReceipt) == 136U);
static_assert(sizeof(NativeLocomotionObservationQuery) == 80U);
static_assert(sizeof(NativeLocomotionObservation) == 360U);
static_assert(sizeof(NativeLocomotionBufferInfo) == 40U);
static_assert(offsetof(NativeLocomotionHandle, objectId) == 24U);
static_assert(offsetof(NativeLocomotionCommand, directionX) == 152U);
static_assert(offsetof(NativeLocomotionObservation, desiredVelocityX) == 208U);
static_assert(offsetof(NativeLocomotionBufferInfo, publicationEpoch) == 32U);

static_assert(sizeof(NativeNavigationAbiHeader) == 8U);
static_assert(sizeof(NativeNavigationWorldHandle) == 16U);
static_assert(sizeof(NativeNavigationOwnerHandle) == 32U);
static_assert(sizeof(NativeNavigationRequestHandle) == 48U);
static_assert(sizeof(NativeNavigationRouteHandle) == 48U);
static_assert(sizeof(NativeNavigationLocation) == 64U);
static_assert(sizeof(NativeNavigationProfile) == 320U);
static_assert(sizeof(NativeNavigationObjectToLocationRequest) == 416U);
static_assert(sizeof(NativeNavigationObjectToObjectRequest) == 360U);
static_assert(sizeof(NativeNavigationSubmitReceipt) == 264U);
static_assert(sizeof(NativeNavigationRoutePoint) == 72U);
static_assert(sizeof(NativeNavigationBufferInfo) == 32U);
static_assert(sizeof(NativeNavigationAgentObjectIdentity) == 24U);
static_assert(sizeof(NativeNavigationAgentIdentity) == 64U);
static_assert(sizeof(NativeNavigationAgentResolveRequest) == 16U);
static_assert(sizeof(NativeNavigationAgentIdentitySnapshot) == 80U);
static_assert(sizeof(NativeNavigationAgentCommand) == 176U);
static_assert(sizeof(NativeNavigationAgentCommandReceipt) == 104U);
static_assert(sizeof(NativeNavigationAgentReceiptQuery) == 80U);
static_assert(sizeof(NativeNavigationAgentStatusQuery) == 72U);
static_assert(sizeof(NativeNavigationAgentStatusSnapshot) == 48U);
static_assert(sizeof(NativeNavigationAgentGuidanceQuery) == 72U);
static_assert(sizeof(NativeNavigationAgentGuidanceSnapshot) == 304U);
static_assert(offsetof(NativeNavigationObjectToLocationRequest, header) == 0U);
static_assert(offsetof(NativeNavigationObjectToObjectRequest, header) == 0U);
static_assert(offsetof(NativeNavigationSubmitReceipt, header) == 0U);
static_assert(offsetof(NativeNavigationRequestSnapshot, header) == 0U);
static_assert(offsetof(NativeNavigationRouteValidationRequest, header) == 0U);
static_assert(offsetof(NativeNavigationInvalidationRecord, header) == 0U);
static_assert(offsetof(NativeNavigationAgentResolveRequest, header) == 0U);
static_assert(offsetof(NativeNavigationAgentIdentitySnapshot, header) == 0U);
static_assert(offsetof(NativeNavigationAgentCommand, header) == 0U);
static_assert(offsetof(NativeNavigationAgentCommandReceipt, header) == 0U);
static_assert(offsetof(NativeNavigationAgentReceiptQuery, header) == 0U);
static_assert(offsetof(NativeNavigationAgentStatusQuery, header) == 0U);
static_assert(offsetof(NativeNavigationAgentStatusSnapshot, header) == 0U);
static_assert(offsetof(NativeNavigationAgentGuidanceQuery, header) == 0U);
static_assert(offsetof(NativeNavigationAgentGuidanceSnapshot, header) == 0U);

class Engine;

// The editor executable registers a plain function pointer so gameplay code can
// stop Play Mode without the engine DLL depending directly on editor headers.
using ApplicationEditorStopPlayModeCallback = void (*)();

// MainEngine registers the active host engine so Application.Quit() can signal
// the standalone runtime loop from inside the script bridge.
TERRAENGINE_API void SetApplicationHostEngine(Engine* engine);
TERRAENGINE_API void SetApplicationEditorStopPlayModeCallback(ApplicationEditorStopPlayModeCallback callback);

// MainEngine calls this only at a protected mutation flush. It publishes typed
// managed requests for scene metadata, prefab lifecycle, and resource release.
TERRAENGINE_API void FlushManagedRuntimeRequests();

// Water read-only ABI is independent of previously released runtime packets.
inline constexpr std::uint32_t kNativeWaterAbiVersion=1u;
enum class NativeWaterStatus : std::uint32_t
{
	Success=0,Unavailable=1,InvalidArgument=2,InvalidPosition=3,
	StaleScene=4,StaleEpoch=5,StalePublication=6,InvalidPublication=7,VersionMismatch=8
};
#pragma pack(push,8)
struct NativeWaterAbiHeader {std::uint32_t version,size;};
struct NativeWaterPublicationStamp {std::uint64_t sceneGeneration,publicationRevision,epoch,tick;double seconds;};
struct NativeWaterBodyIdentity
{
	std::uint64_t objectIdFirst,objectIdSecond,sceneGeneration,objectGeneration,componentGeneration,authoredRevision,transformRevision;
};
struct NativeWaterVector3d {double x,y,z;};
struct NativeWaterPublicationSnapshot {NativeWaterAbiHeader header;NativeWaterStatus status;std::uint32_t reserved;NativeWaterPublicationStamp stamp;};
struct NativeWaterSampleQuery {NativeWaterAbiHeader header;std::uint32_t domain,reserved;NativeWorldPosition position;NativeWaterPublicationStamp expected;};
struct NativeWaterSample
{
	NativeWaterAbiHeader header;NativeWaterStatus status;std::uint32_t wet,domain,disturbanceReason;
	NativeWaterPublicationStamp publication;NativeWaterBodyIdentity body;NativeWorldPosition surfacePosition;
	NativeWaterVector3d normal,surfaceVelocity,meanCurrent;double bottomDepth;std::uint32_t geometryReason,worldError;
};
#pragma pack(pop)
static_assert(sizeof(NativeWaterPublicationStamp)==40&&sizeof(NativeWaterBodyIdentity)==56);
static_assert(sizeof(NativeWaterPublicationSnapshot)==56&&sizeof(NativeWaterSampleQuery)==104&&sizeof(NativeWaterSample)==256);
static_assert(offsetof(NativeWaterSampleQuery,position)==16&&offsetof(NativeWaterSampleQuery,expected)==64);
static_assert(offsetof(NativeWaterSample,publication)==24&&offsetof(NativeWaterSample,body)==64&&offsetof(NativeWaterSample,surfacePosition)==120);
static_assert(offsetof(NativeWaterSample,normal)==168&&offsetof(NativeWaterSample,bottomDepth)==240&&offsetof(NativeWaterSample,geometryReason)==248);

extern "C" {
	TERRAENGINE_API std::uint32_t Native_Water_GetAbiVersion();
	TERRAENGINE_API NativeWaterStatus Native_Water_ReadPublication(NativeWaterPublicationSnapshot*);
	TERRAENGINE_API NativeWaterStatus Native_Water_Sample(const NativeWaterSampleQuery*,NativeWaterSample*);
	// Logging
	TERRAENGINE_API void Native_Log(int level, const char* message, const char* function, int line);

	// Application control and metadata
	TERRAENGINE_API void Native_Application_Quit();
	TERRAENGINE_API void Native_Application_OpenURL(const char* url);
	TERRAENGINE_API const char* Native_Application_GetPersistentDataPath();
	TERRAENGINE_API const char* Native_Application_GetStreamingAssetsPath();
	TERRAENGINE_API bool Native_Application_IsEditor();
	TERRAENGINE_API std::uint32_t Native_Application_GetPlatform();
	TERRAENGINE_API const char* Native_Application_GetProductName();
	TERRAENGINE_API const char* Native_Application_GetVersion();

	// Object Management
	TERRAENGINE_API void Native_Object_Destroy(uint32_t objectId);
	TERRAENGINE_API const char* Native_Object_GetName(uint32_t objectId);
	TERRAENGINE_API void Native_Object_SetName(uint32_t objectId, const char* name);
	TERRAENGINE_API const char* Native_Object_GetTag(uint32_t objectId);
	TERRAENGINE_API void Native_Object_SetTag(uint32_t objectId, const char* tag);
	TERRAENGINE_API const char* Native_Object_GetLayer(uint32_t objectId);
	TERRAENGINE_API void Native_Object_SetLayer(uint32_t objectId, const char* layer);
	TERRAENGINE_API bool Native_Object_GetActive(uint32_t objectId);
	TERRAENGINE_API bool Native_Object_GetActiveInHierarchy(uint32_t objectId);
	TERRAENGINE_API void Native_Object_SetActive(uint32_t objectId, bool active);
	TERRAENGINE_API bool Native_Object_GetStatic(uint32_t objectId);
	TERRAENGINE_API void Native_Object_SetStatic(uint32_t objectId, bool isStatic);
	TERRAENGINE_API uint32_t Native_Object_Find(const char* name);
	TERRAENGINE_API uint32_t Native_Object_FindWithTag(const char* tag);
	TERRAENGINE_API const char* Native_MeshRenderer_GetMesh(uint32_t objectId);
	TERRAENGINE_API void Native_MeshRenderer_SetMesh(uint32_t objectId, const char* assetReference);
	TERRAENGINE_API const char* Native_MeshRenderer_GetMaterial(uint32_t objectId);
	TERRAENGINE_API void Native_MeshRenderer_SetMaterial(uint32_t objectId, const char* assetReference);

	// Reflection-backed component access
	TERRAENGINE_API bool Native_HasComponent(uint32_t objectId, const char* componentType);
	TERRAENGINE_API bool Native_AddComponent(uint32_t objectId, const char* componentType);
	TERRAENGINE_API std::uint64_t Native_Object_GetMetadataGeneration(uint32_t objectId);
	TERRAENGINE_API std::uint64_t Native_Object_GetComponentGeneration(uint32_t objectId);
	TERRAENGINE_API std::uint64_t Native_Object_GetBindingGeneration(uint32_t objectId);
	// Copy the current UUID for a managed object's first locomotion bind. An
	// invalid entity or null output is rejected without writing the caller buffer.
	TERRAENGINE_API NativeRuntimeStatus Native_Object_ReadUuid(uint32_t objectId, NativePhysicsUuid* uuid);
	TERRAENGINE_API void Native_GetComponentProperty(uint32_t objectId, const char* componentType, const char* propertyName, void* outValue, int type);
	TERRAENGINE_API void Native_SetComponentProperty(uint32_t objectId, const char* componentType, const char* propertyName, void* inValue, int type);
	// Transform has a dedicated exact ABI. Submissions only enqueue typed spatial
	// transactions and therefore become visible at a protected scene boundary.
	TERRAENGINE_API NativeRuntimeStatus Native_Transform_ReadWorldPose(uint32_t objectId, NativeWorldPose* pose);
	TERRAENGINE_API NativeRuntimeStatus Native_Transform_SubmitWorldPose(uint32_t objectId, const NativeWorldPose* pose);
	TERRAENGINE_API NativeRuntimeStatus Native_Transform_TranslateWorld(uint32_t objectId, const NativeWorldDelta* delta);
	TERRAENGINE_API const char* Native_GetComponentStringProperty(uint32_t objectId, const char* componentType, const char* propertyName);
	TERRAENGINE_API void Native_SetComponentStringProperty(uint32_t objectId, const char* componentType, const char* propertyName, const char* value);
	TERRAENGINE_API bool Native_RemoveComponent(uint32_t objectId, const char* componentType);

	// Audio controls use the same typed queue for native, managed, and editor
	// producers, while reads return only the latest protected commit snapshot.
	TERRAENGINE_API std::uint32_t Native_Audio_GetAbiVersion();
	TERRAENGINE_API NativeAudioStatus Native_Audio_SubmitCommand(
		const NativeAudioCommandRequest* request,
		NativeAudioCommandReceipt* receipt);
	TERRAENGINE_API NativeAudioStatus Native_Audio_BindSource(
		std::uint32_t objectEntity, NativeAudioSourceBinding* binding);
	TERRAENGINE_API NativeAudioStatus Native_Audio_ReadPlayback(
		std::uint32_t legacyObjectEntity, std::uint32_t legacyComponentGeneration, void* legacyState);
	TERRAENGINE_API NativeAudioStatus Native_Audio_ReadPlaybackV2(
		const NativeAudioSourceBinding* binding, NativeAudioPlaybackState* state);
	TERRAENGINE_API NativeAudioStatus Native_Audio_ReadMasterMix(NativeAudioMixState* state);
	TERRAENGINE_API NativeAudioStatus Native_Audio_SetMasterMix(const NativeAudioMixState* state);

	// Navigation ABI v2. Every object request is copied and all route/invalidation
	// arrays use explicit caller-owned capacity/count records. No API returns a
	// provider pointer or invokes a managed callback from a worker thread.
	TERRAENGINE_API std::uint32_t Native_Navigation_GetAbiVersion();
	TERRAENGINE_API NativeNavigationStatus Native_Navigation_RequestObjectToLocation(
		const NativeNavigationObjectToLocationRequest* request, NativeNavigationSubmitReceipt* receipt);
	TERRAENGINE_API NativeNavigationStatus Native_Navigation_RequestObjectToObject(
		const NativeNavigationObjectToObjectRequest* request, NativeNavigationSubmitReceipt* receipt);
	TERRAENGINE_API NativeNavigationStatus Native_Navigation_ReadRequest(
		const NativeNavigationRequestHandle* request, NativeNavigationRequestSnapshot* snapshot);
	TERRAENGINE_API NativeNavigationStatus Native_Navigation_CopyRoute(
		const NativeNavigationRouteHandle* route, NativeNavigationRoutePoint* points,
		std::uint32_t capacity, NativeNavigationBufferInfo* info);
	TERRAENGINE_API NativeNavigationStatus Native_Navigation_CancelRequest(
		const NativeNavigationCancellationRequest* request, NativeNavigationSubmitReceipt* receipt);
	TERRAENGINE_API NativeNavigationStatus Native_Navigation_ReleaseResult(
		const NativeNavigationCancellationRequest* request, NativeNavigationSubmitReceipt* receipt);
	TERRAENGINE_API NativeNavigationStatus Native_Navigation_ValidateRoute(
		const NativeNavigationRouteValidationRequest* request, NativeNavigationRouteValidationResult* result);
	TERRAENGINE_API NativeNavigationStatus Native_Navigation_CopyInvalidations(
		const NativeNavigationInvalidationCursor* cursor, NativeNavigationInvalidationRecord* records,
		std::uint32_t capacity, NativeNavigationBufferInfo* info);

	// Optional NavigationAgent ABI v1. Calls only consume copied records and the
	// protected immutable entity-binding snapshot; they never borrow ECS memory.
	TERRAENGINE_API std::uint32_t Native_NavigationAgent_GetAbiVersion();
	TERRAENGINE_API NativeNavigationStatus Native_NavigationAgent_ResolveIdentity(
		const NativeNavigationAgentResolveRequest* request, NativeNavigationAgentIdentitySnapshot* snapshot);
	TERRAENGINE_API NativeNavigationStatus Native_NavigationAgent_SubmitCommand(
		const NativeNavigationAgentCommand* command, NativeNavigationAgentCommandReceipt* receipt);
	TERRAENGINE_API NativeNavigationStatus Native_NavigationAgent_ReadReceipt(
		const NativeNavigationAgentReceiptQuery* query, NativeNavigationAgentCommandReceipt* receipt);
	TERRAENGINE_API NativeNavigationStatus Native_NavigationAgent_ReadStatus(
		const NativeNavigationAgentStatusQuery* query, NativeNavigationAgentStatusSnapshot* snapshot);
	TERRAENGINE_API NativeNavigationStatus Native_NavigationAgent_ReadGuidance(
		const NativeNavigationAgentGuidanceQuery* query, NativeNavigationAgentGuidanceSnapshot* snapshot);

	// Locomotion v1 only accepts complete copied records. Submit is all-or-none;
	// CopyObservations probes and copies from one immutable publication root.
	TERRAENGINE_API std::uint32_t Native_Locomotion_GetAbiVersion();
	TERRAENGINE_API NativeLocomotionStatus Native_Locomotion_Resolve(
		const NativeLocomotionResolveRequest* request, NativeLocomotionResolveResult* result);
	TERRAENGINE_API NativeLocomotionStatus Native_Locomotion_Submit(
		const NativeLocomotionCommandBatch* batch, const NativeLocomotionCommand* commands,
		NativeLocomotionReceipt* receipts, std::uint32_t receiptCapacity, NativeLocomotionBufferInfo* info);
	TERRAENGINE_API NativeLocomotionStatus Native_Locomotion_ReadReceipt(
		const NativeLocomotionReceiptQuery* query, NativeLocomotionReceipt* receipt);
	TERRAENGINE_API NativeLocomotionStatus Native_Locomotion_CopyObservations(
		const NativeLocomotionObservationQuery* query, NativeLocomotionObservation* observations,
		std::uint32_t capacity, NativeLocomotionBufferInfo* info);

	// Graphics ABI v1 queues runtime-only settings for RenderSystem's protected
	// boundary. These calls never persist project authoring files from gameplay.
	TERRAENGINE_API std::uint32_t Native_Graphics_GetAbiVersion();
	TERRAENGINE_API NativeGraphicsStatus Native_Graphics_ReadRenderSettings(NativeGraphicsRenderSettings* settings);
	TERRAENGINE_API NativeGraphicsStatus Native_Graphics_SubmitRuntimeRenderSettings(const NativeGraphicsRenderSettings* settings);
	TERRAENGINE_API NativeGraphicsStatus Native_Graphics_SubmitRuntimeQualityPreset(std::uint32_t preset);
	TERRAENGINE_API NativeGraphicsStatus Native_Graphics_ReadQualityPreset(std::uint32_t* preset);
	TERRAENGINE_API std::uint64_t Native_Graphics_GetRuntimeSettingsGeneration();
	// V2 validates the exact packet and bounded arrays before queue admission.
	// Receipts and settings return copied ownership, never a renderer pointer.
	TERRAENGINE_API std::uint32_t Native_GraphicsSettings_GetAbiVersion();
	TERRAENGINE_API std::uint32_t Native_PostProcessAuthoring_GetAbiVersion();
	TERRAENGINE_API NativeGraphicsSettingsStatus Native_PostProcessAuthoring_Read(
		const NativeGraphicsSettingsTargetPacket* target, char* output, std::uint32_t capacity, std::uint32_t* required);
	TERRAENGINE_API NativeGraphicsSettingsStatus Native_PostProcessAuthoring_ReadReceipt(
		std::uint64_t requestId, char* output, std::uint32_t capacity, std::uint32_t* required);
	TERRAENGINE_API NativeGraphicsSettingsStatus Native_PostProcessAuthoring_Submit(
		const NativeGraphicsSettingsTargetPacket* target, const std::uint8_t* payload,
		std::uint32_t size, NativeGraphicsSettingsReceiptPacket* receipt);
	TERRAENGINE_API NativeGraphicsSettingsStatus Native_GraphicsSettings_Submit(
		const NativeGraphicsSettingsRequestPacket* request, const NativeGraphicsSettingsValuePacket* values,
		const char* utf8Values, NativeGraphicsSettingsReceiptPacket* receipt);
	// Query buffers are caller-owned UTF-8 JSON. requiredBytes includes the NUL
	// terminator. A null destination and zero capacity performs only sizing.
	TERRAENGINE_API NativeGraphicsSettingsStatus Native_GraphicsSettings_Discover(
		char* destination, std::uint32_t capacity, std::uint32_t* requiredBytes);
	// Scoped discovery validates the exact copied target before querying its
	// capabilities. The original no-target export remains available unchanged.
	TERRAENGINE_API NativeGraphicsSettingsStatus Native_GraphicsSettings_DiscoverScoped(
		const NativeGraphicsSettingsTargetPacket* target,
		char* destination, std::uint32_t capacity, std::uint32_t* requiredBytes);
	TERRAENGINE_API NativeGraphicsSettingsStatus Native_GraphicsSettings_Read(
		const NativeGraphicsSettingsTargetPacket* target,
		char* destination, std::uint32_t capacity, std::uint32_t* requiredBytes);
	TERRAENGINE_API NativeGraphicsSettingsStatus Native_GraphicsSettings_ReadReceipt(
		std::uint64_t requestId, char* destination, std::uint32_t capacity, std::uint32_t* requiredBytes);
	TERRAENGINE_API NativeGraphicsSettingsStatus Native_GraphicsSettings_ResolveCamera(
		std::uint32_t objectId, NativeGraphicsSettingsTargetPacket* target);
	// Mutation calls admit exactly once and return a fixed receipt. They never
	// repeat filesystem operations as a side effect of a query-buffer size retry.
	TERRAENGINE_API NativeGraphicsSettingsStatus Native_GraphicsSettings_SavePreferences(
		const char* name, std::uint32_t nameBytes, const NativeGraphicsSettingsTargetPacket* target,
		std::uint64_t expectedStoreRevision, NativeGraphicsSettingsReceiptPacket* receipt);
	TERRAENGINE_API NativeGraphicsSettingsStatus Native_GraphicsSettings_RestorePreferences(
		const char* name, std::uint32_t nameBytes, const NativeGraphicsSettingsTargetPacket* target,
		NativeGraphicsSettingsReceiptPacket* receipt);
	TERRAENGINE_API NativeGraphicsSettingsStatus Native_GraphicsSettings_CancelStaged(
		std::uint64_t requestId, NativeGraphicsSettingsReceiptPacket* receipt);

	// Hierarchy, immutable input/time snapshots, scene lifecycle/settings,
	// resource residency, and full physics settings use one copied dispatcher.
	TERRAENGINE_API NativeRuntimeStatus Native_Runtime_Invoke(const NativeRuntimeRequest* request, void* packet);

	// Runtime UI queries let gameplay scripts react to authored .tuiml buttons
	// without reaching into editor-only state or native engine internals.
	TERRAENGINE_API bool Native_UI_WasElementClicked(const char* elementId);
	TERRAENGINE_API bool Native_UI_IsElementHovered(const char* elementId);
	TERRAENGINE_API std::uint64_t Native_UI_GetInteractionFrame();
	TERRAENGINE_API void* Native_UI_CreateElement(int elementType);
	TERRAENGINE_API void Native_UI_ReleaseHandle(void* elementHandle);
	TERRAENGINE_API void* Native_UI_GetRootElement(uint32_t objectId);
	TERRAENGINE_API void* Native_UI_FindElementById(void* elementHandle, const char* elementId);
	TERRAENGINE_API int Native_UI_GetElementType(void* elementHandle);
	TERRAENGINE_API bool Native_UI_IsHandleAlive(void* elementHandle);
	TERRAENGINE_API const char* Native_UI_GetElementId(void* elementHandle);
	TERRAENGINE_API void Native_UI_SetElementId(void* elementHandle, const char* elementId);
	TERRAENGINE_API const char* Native_UI_GetElementText(void* elementHandle);
	TERRAENGINE_API void Native_UI_SetElementText(void* elementHandle, const char* text);
	TERRAENGINE_API bool Native_UI_GetElementVisible(void* elementHandle);
	TERRAENGINE_API void Native_UI_SetElementVisible(void* elementHandle, bool visible);
	TERRAENGINE_API void Native_UI_AddChild(void* parentHandle, void* childHandle);
	TERRAENGINE_API void Native_UI_RemoveChild(void* parentHandle, void* childHandle);
	TERRAENGINE_API void Native_UI_ClearChildren(void* parentHandle);
	TERRAENGINE_API void Native_UI_SetStyleFloat(void* elementHandle, int property, float value);
	TERRAENGINE_API float Native_UI_GetStyleFloat(void* elementHandle, int property);
	TERRAENGINE_API void Native_UI_SetStyleColor(void* elementHandle, int property, float x, float y, float z, float w);
	TERRAENGINE_API void Native_UI_GetStyleColor(void* elementHandle, int property, float* outX, float* outY, float* outZ, float* outW);
	TERRAENGINE_API bool Native_UI_SetEventCallback(void* elementHandle, int eventType, bool enabled);

	// Scene transactions let managed callbacks submit structural/reflection
	// writes as one validated batch instead of mutating live ObjectManager state.
	TERRAENGINE_API const char* Native_Scene_SubmitTransactionJson(const char* transactionJson);

	// Visibility streaming requests are non-blocking. Status reads copy the
	// current immutable record; release is deferred to the protected frame end.
	TERRAENGINE_API bool Native_ResourceStreaming_Preload(const char* assetReference, int assetType);

	// Script binding helpers bypass the generic property layer because gameplay
	// scripts live inside one ordered binding container component.
	TERRAENGINE_API bool Native_ScriptComponent_AddBinding(uint32_t objectId, const char* className);
	TERRAENGINE_API bool Native_ScriptComponent_HasBinding(uint32_t objectId, const char* className);
	TERRAENGINE_API const char* Native_ScriptComponent_GetBindingPayload(uint32_t objectId, const char* bindingId);
	TERRAENGINE_API std::uint64_t Native_ScriptComponent_GetBindingVersion(uint32_t objectId, const char* bindingId);
	TERRAENGINE_API void Native_ScriptComponent_ReportObservedVersion(uint32_t objectId, const char* bindingId, std::uint64_t observedVersion);
	TERRAENGINE_API bool Native_ScriptComponent_SetBindingValue(uint32_t objectId, const char* bindingId, const char* fieldPath, const char* valueKind, const char* valueJson, const char* compatibility, const char* sourceTypeFingerprint);
	TERRAENGINE_API bool Native_ScriptComponent_RemoveBindingValue(uint32_t objectId, const char* bindingId, const char* fieldPath);
	TERRAENGINE_API void Native_Scripting_PushDispatchContext(uint32_t objectId, const char* bindingId, std::uint64_t frameOrder, int workerDispatch, int exportMode, std::uint64_t objectGeneration, std::uint64_t componentGeneration, std::uint64_t bindingGeneration);
	TERRAENGINE_API void Native_Scripting_PopDispatchContext();
	TERRAENGINE_API void Native_Scripting_ReportBridgeCacheCounters(std::uint64_t hits, std::uint64_t misses, std::uint64_t avoidedCalls);

	// Animation ABI v1. Reads copy complete protected-boundary snapshots; a null
	// data pointer with zero capacity is the supported count-query form.
	TERRAENGINE_API std::uint16_t Native_Animation_GetAbiVersion();
	TERRAENGINE_API NativeAnimationStatus Native_Animation_ResolveAnimator(
		std::uint32_t objectEntity,
		NativeAnimationAnimatorHandleRecord* animator);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_SubmitCommand(
		const NativeAnimationCommandRequest* request,
		NativeAnimationCommandReceipt* receipt);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CancelCommand(
		const NativeAnimationCancellationRequest* request,
		NativeAnimationCommandReceipt* receipt);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_ReadReceipt(
		const NativeAnimationReceiptQuery* query,
		NativeAnimationCommandReceipt* receipt);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_QueryCapability(
		const NativeAnimationCapabilityQuery* query,
		NativeAnimationCapabilityResult* result);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_ReadState(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationStateSnapshot* snapshot);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopyParameters(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationNamedValue* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopyCurves(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationNamedValue* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopyMorphs(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationNamedValue* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopyBones(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationBoneSnapshot* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopySockets(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationSocketSnapshot* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopyEvents(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationEvent* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopyEventBatch(
		NativeAnimationEvent* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopyRootMotionResults(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationRootMotionResult* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_ApplyRootMotion(
		const NativeAnimationRootMotionApplicationRequest* request,
		NativeAnimationRootMotionApplicationReceipt* receipt);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopyRootMotionResultDetails(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationRootMotionResultDetails* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_SubmitProceduralGoal(
		const NativeAnimationProceduralGoalCommand* request,
		NativeAnimationProceduralGoalReceipt* receipt);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopyProceduralResults(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationProceduralResultSnapshot* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);
	// Advanced records are copied deferred requests.  Until their scheduler-owned
	// owners are connected, valid calls return Unsupported instead of aliasing a
	// compiler, physics world, or deterministic history object.
	TERRAENGINE_API NativeAnimationStatus Native_Animation_SubmitRetargetRequest(
		const NativeAnimationRetargetRequest* request,
		NativeAnimationRetargetReceipt* receipt);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopyRetargetSnapshots(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationRetargetSnapshot* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_SubmitMotionMatchRequest(
		const NativeAnimationMotionMatchRequest* request,
		NativeAnimationMotionMatchReceipt* receipt);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopyMotionMatchSnapshots(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationMotionMatchSnapshot* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);
	// V2 records are additive: existing callers retain the frozen v1 strides,
	// while typed queries and detailed result validity remain copied and bounded.
	TERRAENGINE_API NativeAnimationStatus Native_Animation_SubmitMotionMatchQueryV2(
		const NativeAnimationMotionMatchQueryRequestV2* request,
		NativeAnimationMotionMatchQueryReceiptV2* receipt);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopyMotionMatchResultsV2(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationMotionMatchResultV2* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_SubmitRagdollRequest(
		const NativeAnimationRagdollRequest* request,
		NativeAnimationRagdollReceipt* receipt);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopyRagdollSnapshots(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationRagdollSnapshot* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_SubmitDeterminismRequest(
		const NativeAnimationDeterminismRequest* request,
		NativeAnimationDeterminismReceipt* receipt);
	TERRAENGINE_API NativeAnimationStatus Native_Animation_CopyDeterminismSnapshots(
		const NativeAnimationAnimatorHandle* animator,
		NativeAnimationDeterminismSnapshot* values,
		std::uint32_t capacity,
		NativeAnimationBufferInfo* info);

	// Physics ABI v1. Every record begins with NativePhysicsAbiHeader and is
	// copied across the boundary, making reload and world teardown safe.
	TERRAENGINE_API std::uint32_t Native_Physics_GetAbiVersion();
	TERRAENGINE_API NativePhysicsStatus Native_Physics_SubmitBodyCommand(const NativePhysicsBodyCommandRequest* request, NativePhysicsCommandReceipt* receipt);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_SubmitCharacterCommand(const NativePhysicsCharacterCommandRequest* request, NativePhysicsCommandReceipt* receipt);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_QueryImmediate(const NativePhysicsQueryRequest* request, NativePhysicsQueryResultInfo* resultInfo, NativePhysicsQueryHit* hits, std::uint32_t hitCapacity, std::uint32_t* requiredHitCount);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_SubmitQuery(const NativePhysicsQueryRequest* request, NativePhysicsQueryReceipt* receipt);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_SubmitQueryBatch(const NativePhysicsQueryRequest* requests, std::uint32_t requestCount, NativePhysicsQueryReceipt* receipts, std::uint32_t receiptCapacity, std::uint32_t* requiredReceiptCount);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_ReadQuery(const NativePhysicsQueryHandle* handle, NativePhysicsQueryResultInfo* resultInfo, NativePhysicsQueryHit* hits, std::uint32_t hitCapacity, std::uint32_t* requiredHitCount);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_CancelQuery(const NativePhysicsQueryHandle* handle);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_CopyBodyStates(NativePhysicsBodyState* states, std::uint32_t stateCapacity, std::uint32_t* requiredStateCount);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_CopyCharacterStates(NativePhysicsCharacterState* states, std::uint32_t stateCapacity, std::uint32_t* requiredStateCount);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_SubscribeEvents(const NativePhysicsEventSubscriptionRequest* request, NativePhysicsEventSubscription* subscription);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_UnsubscribeEvents(const NativePhysicsEventSubscription* subscription);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_CopyEvents(NativePhysicsEvent* events, std::uint32_t eventCapacity, std::uint32_t* requiredEventCount, std::uint64_t* sourceTick);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_ReadSettings(NativePhysicsSettingsSnapshot* settings);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_ResolveIdentity(std::uint32_t objectEntity, NativePhysicsIdentitySnapshot* identity);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_ResolveBody(std::uint32_t objectEntity, NativePhysicsBodyState* state);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_ResolveCharacter(std::uint32_t objectEntity, NativePhysicsCharacterState* state);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_CopyColliderRecords(std::uint32_t objectEntity, NativePhysicsColliderRecord* records, std::uint32_t recordCapacity, std::uint32_t* requiredRecordCount);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_ReplaceColliderRecords(std::uint32_t objectEntity, const NativePhysicsColliderRecord* records, std::uint32_t recordCount);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_CopyConstraintRecords(std::uint32_t objectEntity, NativePhysicsConstraintRecord* records, std::uint32_t recordCapacity, std::uint32_t* requiredRecordCount);
	TERRAENGINE_API NativePhysicsStatus Native_Physics_ReplaceConstraintRecords(std::uint32_t objectEntity, const NativePhysicsConstraintRecord* records, std::uint32_t recordCount);
}
