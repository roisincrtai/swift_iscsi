import Foundation
import Security

/// CHAP credentials for one target, kept in the user's keychain (never in
/// the config file), keyed by target IQN.
struct ChapCredentials: Codable, Equatable {
    var username: String
    var secret: String
    var mutualEnabled: Bool
    var mutualUsername: String
    var mutualSecret: String
}

enum ChapKeychain {
    private static let service = "com.cetuslab.cetusiscsi.initiator.chap"

    private static func baseQuery(_ targetName: String) -> [String: Any] {
        [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: targetName,
        ]
    }

    static func load(for targetName: String) -> ChapCredentials? {
        var query = baseQuery(targetName)
        query[kSecReturnData as String] = true
        query[kSecMatchLimit as String] = kSecMatchLimitOne
        var item: CFTypeRef?
        guard SecItemCopyMatching(query as CFDictionary, &item) == errSecSuccess,
              let data = item as? Data else { return nil }
        return try? JSONDecoder().decode(ChapCredentials.self, from: data)
    }

    @discardableResult
    static func save(_ credentials: ChapCredentials, for targetName: String) -> Bool {
        guard let data = try? JSONEncoder().encode(credentials) else { return false }
        let query = baseQuery(targetName)
        let update: [String: Any] = [kSecValueData as String: data]
        let status = SecItemUpdate(query as CFDictionary, update as CFDictionary)
        if status == errSecItemNotFound {
            var add = query
            add[kSecValueData as String] = data
            add[kSecAttrLabel as String] = "Cetus iSCSI CHAP: \(targetName)"
            add[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlock
            return SecItemAdd(add as CFDictionary, nil) == errSecSuccess
        }
        return status == errSecSuccess
    }

    static func delete(for targetName: String) {
        SecItemDelete(baseQuery(targetName) as CFDictionary)
    }
}
