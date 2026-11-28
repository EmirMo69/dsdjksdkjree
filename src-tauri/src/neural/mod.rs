pub mod adapter;
pub mod classifier;
pub mod encoder;
pub mod model;

pub use adapter::NativeNnSkeleton;
pub use classifier::{classify_board, swap_colors, BoardClassification, Regime};
pub use encoder::{encode_features, FEATURE_DIM, FEATURE_SCHEMA_VERSION};
pub use model::{
    Activation, BgModelHeader, LayerSpec, LoadedBgModel, BGMODEL_MAGIC,
};
