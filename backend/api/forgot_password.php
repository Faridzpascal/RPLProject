<?php
/**
 * API Endpoint: POST /backend/api/forgot_password.php
 * Mereset password pengguna setelah memverifikasi username, email, dan kode pemulihan
 * Smart Plant Dashboard - University RPL IoT Project
 */

require_once __DIR__ . '/../helpers/auth_check.php';
require_once __DIR__ . '/../helpers/rate_limiter.php';
require_once __DIR__ . '/../helpers/user_auth.php';
require_once __DIR__ . '/../config/database.php';

sendCorsHeaders();
handleCorsPreflight();

if (($_SERVER['REQUEST_METHOD'] ?? 'POST') !== 'POST') {
    http_response_code(405);
    echo json_encode([
        "status"  => "error",
        "message" => "Metode HTTP tidak diizinkan. Gunakan POST."
    ], JSON_UNESCAPED_UNICODE);
    exit();
}

$raw_input = file_get_contents("php://input");
$data = json_decode($raw_input, true);

$username     = trim((string)($data['username'] ?? $_POST['username'] ?? ''));
$email        = strtolower(trim((string)($data['email'] ?? $_POST['email'] ?? '')));
$recoveryCode = trim((string)($data['recovery_code'] ?? $_POST['recovery_code'] ?? ''));
$newPassword  = (string)($data['new_password'] ?? $_POST['new_password'] ?? '');

$validationError = validatePasswordResetInput($username, $email, $recoveryCode, $newPassword);
if ($validationError !== null) {
    http_response_code(400);
    echo json_encode([
        "status"  => "error",
        "message" => $validationError
    ], JSON_UNESCAPED_UNICODE);
    exit();
}

// Rate limit percobaan reset password (anti brute-force kode pemulihan)
$rateLimitKey = 'reset|' . getClientIpAddress() . '|' . strtolower($username);
$rateLimit = checkLoginRateLimit($rateLimitKey, 5, 300);
if (!$rateLimit['allowed']) {
    header("Retry-After: {$rateLimit['retry_after']}");
    http_response_code(429);
    echo json_encode([
        "status"  => "error",
        "message" => "Terlalu banyak percobaan reset password gagal. Coba lagi dalam {$rateLimit['retry_after']} detik."
    ], JSON_UNESCAPED_UNICODE);
    exit();
}

$database = new Database();
$db = $database->getConnection();

try {
    ensureUserRecoverySchema($db);

    $stmt = $db->prepare(
        "SELECT id, email, recovery_code_hash
         FROM users
         WHERE username = :username AND LOWER(email) = :email
         LIMIT 1"
    );
    $stmt->bindParam(':username', $username, PDO::PARAM_STR);
    $stmt->bindParam(':email', $email, PDO::PARAM_STR);
    $stmt->execute();
    $user = $stmt->fetch();

    if (
        !$user ||
        empty($user['recovery_code_hash']) ||
        !password_verify($recoveryCode, $user['recovery_code_hash'])
    ) {
        recordFailedLoginAttempt($rateLimitKey, 300);
        http_response_code(401);
        echo json_encode([
            "status"  => "error",
            "message" => "Data verifikasi (username, email, atau kode pemulihan) tidak cocok."
        ], JSON_UNESCAPED_UNICODE);
        exit();
    }

    $newHash = password_hash($newPassword, PASSWORD_BCRYPT);
    $stmtUpdate = $db->prepare("UPDATE users SET password = :password WHERE id = :id");
    $stmtUpdate->bindParam(':password', $newHash, PDO::PARAM_STR);
    $stmtUpdate->bindParam(':id', $user['id'], PDO::PARAM_INT);
    $stmtUpdate->execute();

    clearLoginRateLimit($rateLimitKey);

    http_response_code(200);
    echo json_encode([
        "status"  => "success",
        "message" => "Password berhasil diperbarui! Silakan login dengan password baru Anda."
    ], JSON_UNESCAPED_UNICODE);
} catch (PDOException $e) {
    error_log('[API forgot_password.php Error] ' . $e->getMessage());
    http_response_code(500);
    echo json_encode([
        "status"  => "error",
        "message" => "Terjadi kesalahan pada server. Silakan coba lagi nanti."
    ], JSON_UNESCAPED_UNICODE);
}
