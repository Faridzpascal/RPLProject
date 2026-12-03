<?php
/**
 * API Endpoint: POST /backend/api/register.php
 * Mendaftarkan akun pengguna baru dengan password & kode pemulihan ter-hash (bcrypt)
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
$password     = (string)($data['password'] ?? $_POST['password'] ?? '');
$recoveryCode = trim((string)($data['recovery_code'] ?? $_POST['recovery_code'] ?? ''));

$validationError = validateRegistrationInput($username, $email, $password, $recoveryCode);
if ($validationError !== null) {
    http_response_code(400);
    echo json_encode([
        "status"  => "error",
        "message" => $validationError
    ], JSON_UNESCAPED_UNICODE);
    exit();
}

// Rate limit pendaftaran per IP
$rateLimitKey = 'register|' . getClientIpAddress();
$rateLimit = checkLoginRateLimit($rateLimitKey, 10, 600);
if (!$rateLimit['allowed']) {
    header("Retry-After: {$rateLimit['retry_after']}");
    http_response_code(429);
    echo json_encode([
        "status"  => "error",
        "message" => "Terlalu banyak permintaan pendaftaran. Coba lagi dalam {$rateLimit['retry_after']} detik."
    ], JSON_UNESCAPED_UNICODE);
    exit();
}

$database = new Database();
$db = $database->getConnection();

try {
    ensureUserRecoverySchema($db);

    $stmtCheck = $db->prepare("SELECT id FROM users WHERE username = :username OR email = :email LIMIT 1");
    $stmtCheck->bindParam(':username', $username, PDO::PARAM_STR);
    $stmtCheck->bindParam(':email', $email, PDO::PARAM_STR);
    $stmtCheck->execute();

    if ($stmtCheck->fetch()) {
        recordFailedLoginAttempt($rateLimitKey, 600);
        http_response_code(409);
        echo json_encode([
            "status"  => "error",
            "message" => "Username atau email sudah terdaftar."
        ], JSON_UNESCAPED_UNICODE);
        exit();
    }

    $passwordHash = password_hash($password, PASSWORD_BCRYPT);
    $recoveryHash = password_hash($recoveryCode, PASSWORD_BCRYPT);

    $stmtInsert = $db->prepare(
        "INSERT INTO users (username, email, password, recovery_code_hash, created_at)
         VALUES (:username, :email, :password, :recovery_code_hash, NOW())"
    );
    $stmtInsert->bindParam(':username', $username, PDO::PARAM_STR);
    $stmtInsert->bindParam(':email', $email, PDO::PARAM_STR);
    $stmtInsert->bindParam(':password', $passwordHash, PDO::PARAM_STR);
    $stmtInsert->bindParam(':recovery_code_hash', $recoveryHash, PDO::PARAM_STR);
    $stmtInsert->execute();

    http_response_code(201);
    echo json_encode([
        "status"  => "success",
        "message" => "Akun berhasil dibuat! Silakan login menggunakan username dan password Anda.",
        "data"    => [
            "id"       => (int)$db->lastInsertId(),
            "username" => $username,
            "email"    => $email
        ]
    ], JSON_UNESCAPED_UNICODE);
} catch (PDOException $e) {
    error_log('[API register.php Error] ' . $e->getMessage());
    http_response_code(500);
    echo json_encode([
        "status"  => "error",
        "message" => "Terjadi kesalahan pada server. Silakan coba lagi nanti."
    ], JSON_UNESCAPED_UNICODE);
}
