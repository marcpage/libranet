#pragma once

#include <chrono>
#include <cstddef>

namespace types {

// The settings that more than one file names, as the Python node names them.
// Each other is named where it is read.
constexpr auto backup_interval_setting = "backup.interval_seconds";
constexpr auto storage_stall_setting = "backup.storage_stall_seconds";
constexpr auto provisional_trust_attempts_setting = "identity.provisional_trust_attempts";
constexpr auto signature_clock_skew_setting = "identity.signature_clock_skew_seconds";
constexpr auto signature_max_age_setting = "identity.signature_max_age_seconds";
constexpr auto app_wait_setting = "network.app_wait_seconds";
constexpr auto config_hosts_setting = "network.config_hosts";
constexpr auto retry_after_setting = "network.retry_after_seconds";
constexpr auto broadcast_hold_setting = "peers.broadcast_hold_seconds";
constexpr auto bucket_prefix_bits_setting = "peers.bucket_prefix_bits";
constexpr auto connect_timeout_setting = "peers.connect_timeout_seconds";
constexpr auto failed_hold_setting = "peers.failed_search_hold_seconds";
constexpr auto min_neighborhood_setting = "peers.min_neighborhood_connections";
constexpr auto min_outgoing_setting = "peers.min_outgoing_connections";
constexpr auto neighborhood_prefix_bits_setting = "peers.neighborhood_prefix_bits";
constexpr auto next_peer_delay_setting = "peers.next_peer_delay_seconds";
constexpr auto pipeline_depth_setting = "peers.pipeline_depth";
constexpr auto request_timeout_setting = "peers.request_timeout_seconds";
constexpr auto retry_delay_setting = "peers.retry_delay_seconds";
constexpr auto search_passes_setting = "peers.search_passes";
constexpr auto search_workers_setting = "peers.search_workers";
constexpr auto seek_refresh_setting = "peers.seek_refresh_seconds";
constexpr auto turned_away_rest_setting = "peers.turned_away_rest_seconds";
constexpr auto derive_interval_setting = "stats.derive_interval_seconds";
constexpr auto max_address_failures_setting = "stats.max_address_failures";
constexpr auto max_node_failures_setting = "stats.max_node_failures";
constexpr auto seek_entry_ttl_setting = "stats.seek_entry_ttl_seconds";
constexpr auto candidates_timeout_setting = "storage.candidates_timeout_seconds";
constexpr auto max_cached_bundles_setting = "storage.max_cached_bundles";
constexpr auto max_candidates_setting = "storage.max_candidates";
constexpr auto max_bundle_bytes_setting = "storage.max_decompressed_bundle_bytes";
constexpr auto max_hand_offs_setting = "storage.max_hand_offs";
constexpr auto max_object_bytes_setting = "storage.max_object_bytes";
constexpr auto search_cache_ttl_setting = "storage.search_cache_ttl_seconds";
constexpr auto storage_check_interval_setting = "storage.check_interval_seconds";
constexpr auto stored_grace_setting = "storage.stored_grace_seconds";

// The defaults, as the Python node's are, of the settings that more than one
// class takes.
constexpr std::chrono::milliseconds default_retry_after_ms = std::chrono::seconds(5);
constexpr std::size_t default_search_passes = 3;
constexpr std::size_t default_pipeline_depth = 8;
constexpr std::size_t default_max_update_layers = 32;
// Of peers.check_interval_seconds, which the Python node does not have.
constexpr std::chrono::milliseconds default_check_interval_ms = std::chrono::seconds(1);

// The longest a duration may be: far longer than any setting needs, and short
// enough that no clock overflows reaching it.
constexpr std::chrono::seconds longest_duration(1'000'000'000);

} // namespace types
