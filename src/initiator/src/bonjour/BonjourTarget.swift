import Foundation

// ============================================================================
// BonjourTarget — one _iscsi._tcp.local. service instance resolved by the
// initiator.  Populated by BonjourBrowser from DNSServiceBrowse /
// DNSServiceResolve callbacks.  Displayed in the sidebar's "Bonjour" node
// and consumable by DiscoverDialogView (to prefill host/port).
//
// TXT record schema (see target/src/bonjour/bonjour_publisher.cpp):
//   version = 1
//   iqn     = <target IQN>
//   tpgt    = <portal group tag>
//   auth    = "none" | "chap"
//   alias   = optional display alias
// ============================================================================

struct BonjourTarget: Identifiable, Equatable, Hashable {
    /// Stable identity for SwiftUI — combines service instance and interface
    /// so the same IQN reached over two NICs shows as two entries.
    let id: String

    /// Bonjour service instance name — e.g. "iSCSI Target — alpha".  Not
    /// required to be unique across the network; use `id` for selection.
    let instanceName: String

    /// Resolved hostname or IP address (from DNSServiceResolve →
    /// DNSServiceGetAddrInfo).  Guaranteed to be usable as a login endpoint.
    let host: String

    /// TCP port (typically 3260, but whatever the target advertises).
    let port: UInt16

    /// Target IQN extracted from the TXT record.  Drives dedup against
    /// MainWindowController.discoveredTargets.
    let iqn: String

    /// Portal Group Tag — 1 unless the target advertises multiple groups.
    let tpgt: UInt16

    /// True if the TXT record declared `auth=chap`.  The initiator UI can
    /// use this to pre-check the CHAP toggle in DiscoverDialogView.
    let authRequired: Bool

    /// Optional human-friendly alias from the TXT record.  Empty if absent.
    let alias: String

    /// Interface index from the browse reply — needed when re-resolving or
    /// when the same service is visible on multiple NICs.
    let interfaceIndex: UInt32

    /// Convenience — rendered "host:port" for the sidebar / detail pane.
    var endpoint: String {
        "\(host):\(port)"
    }
}
