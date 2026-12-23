const corsHeaders = {
  "Access-Control-Allow-Origin": "*",
  "Access-Control-Allow-Headers": "Authorization, Content-Type",
  "Access-Control-Allow-Methods": "GET,POST,PATCH,PUT,DELETE,OPTIONS",
};

function jsonResponse(body, status = 200) {
  return new Response(JSON.stringify(body), {
    status,
    headers: { ...corsHeaders, "Content-Type": "application/json" },
  });
}

function success(body = {}, status = 200) {
  return jsonResponse(body, status);
}

function error(status, message) {
  return jsonResponse({ error: message }, status);
}

function nowIso() {
  return new Date().toISOString();
}

function activeGameSince() {
  return new Date(Date.now() - 15000).toISOString();
}

function hex(bytes) {
  return Array.from(bytes, (byte) => byte.toString(16).padStart(2, "0")).join("");
}

function randomHex(bytes = 32) {
  return hex(crypto.getRandomValues(new Uint8Array(bytes)));
}

async function sha256(value) {
  const digest = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(value));
  return hex(new Uint8Array(digest));
}

async function hmacSha256(secret, value) {
  const key = await crypto.subtle.importKey(
    "raw",
    new TextEncoder().encode(secret),
    { name: "HMAC", hash: "SHA-256" },
    false,
    ["sign"],
  );
  const digest = await crypto.subtle.sign("HMAC", key, new TextEncoder().encode(value));
  return hex(new Uint8Array(digest));
}

async function pbkdf2(password, salt) {
  const key = await crypto.subtle.importKey(
    "raw",
    new TextEncoder().encode(password),
    "PBKDF2",
    false,
    ["deriveBits"],
  );
  const bits = await crypto.subtle.deriveBits(
    { name: "PBKDF2", salt: new TextEncoder().encode(salt), iterations: 100000, hash: "SHA-256" },
    key,
    256,
  );
  return `pbkdf2$100000$${salt}$${hex(new Uint8Array(bits))}`;
}

async function verifyPassword(password, salt, stored) {
  if (!stored.startsWith("pbkdf2$")) return false;
  const candidate = await pbkdf2(password, salt);
  const candidateHash = candidate.slice(candidate.lastIndexOf("$") + 1);
  const storedHash = stored.slice(stored.lastIndexOf("$") + 1);
  if (candidateHash.length !== storedHash.length) return false;
  let difference = 0;
  for (let i = 0; i < candidateHash.length; i++) {
    difference |= candidateHash.charCodeAt(i) ^ storedHash.charCodeAt(i);
  }
  return difference === 0;
}

function validStudioProject(project) {
  const description = project && project.description !== undefined
    ? project.description
    : "";
  if (!project || typeof project !== "object" || Array.isArray(project) ||
      project.version !== 1 || !validSingleLineText(project.name, 80, false) ||
      !validText(description, 2000) ||
      !validText(project.script, 16384) ||
      !Array.isArray(project.parts) || project.parts.length > 256) {
    return false;
  }
  const names = new Set();
  const validVector = (value, minimum, maximum) =>
    Array.isArray(value) && value.length === 3 &&
    value.every((component) => Number.isFinite(component) &&
      component >= minimum && component <= maximum);
  return project.parts.every((part) => {
    if (!part || typeof part !== "object" || Array.isArray(part) ||
        !validSingleLineText(part.name, 48, false) || names.has(part.name) ||
        !validVector(part.position, -10000, 10000) ||
        !validVector(part.size, 0.05, 1000) ||
        !validVector(part.rotation, -36000, 36000) ||
        !validVector(part.color, 0, 1)) {
      return false;
    }
    names.add(part.name);
    return true;
  });
}

async function readJson(request) {
  try {
    return await request.json();
  } catch {
    return null;
  }
}

function validText(value, max, allowEmpty = true) {
  return typeof value === "string" && value.length <= max &&
    (allowEmpty || value.length > 0) && !/[\u0000-\u0008\u000B\u000C\u000E-\u001F\u007F]/.test(value);
}

function validSingleLineText(value, max, allowEmpty = true) {
  return validText(value, max, allowEmpty) &&
    !/[\u000A\u000D]/.test(value);
}

function validUsername(value) {
  return typeof value === "string" && value.length >= 3 && value.length <= 32 &&
    /^[A-Za-z0-9_-]+$/.test(value);
}

function validDisplayName(value) {
  return typeof value === "string" && value.length > 0 && value.length <= 50 &&
    !/[\u0000-\u001F\u007F]/.test(value) &&
    !value.includes("\u202e") && !value.includes("\u202d");
}

function validHttpUrl(value) {
  if (value === "" || value == null) return true;
  if (typeof value !== "string") return false;
  return /^https?:\/\//i.test(value);
}

function bearer(request) {
  const authorization = request.headers.get("Authorization") || "";
  return authorization.startsWith("Bearer ") ? authorization.slice(7) : null;
}

async function authenticate(request, env) {
  const token = bearer(request);
  if (!token) return null;
  const tokenHash = await sha256(token);
  const row = await env.DB.prepare(
    `SELECT u.id, u.username, u.role
     FROM sessions s JOIN users u ON u.id = s.user_id
     WHERE s.token_hash = ? AND s.expires_at > ?`,
  ).bind(tokenHash, nowIso()).first();
  return row ? { id: row.id, username: row.username, role: row.role } : null;
}

async function requireAuth(request, env) {
  const auth = await authenticate(request, env);
  return auth;
}

async function rateLimit(env, key, limit, windowSeconds) {
  const now = Math.floor(Date.now() / 1000);
  const windowStart = now - (now % windowSeconds);
  const row = await env.DB.prepare(
    "SELECT count, window_start FROM rate_limits WHERE key = ?",
  ).bind(key).first();
  if (!row || row.window_start !== windowStart) {
    await env.DB.prepare(
      "INSERT INTO rate_limits(key, window_start, count) VALUES(?, ?, 1) " +
      "ON CONFLICT(key) DO UPDATE SET window_start = excluded.window_start, count = 1",
    ).bind(key, windowStart).run();
    return true;
  }
  if (row.count >= limit) return false;
  await env.DB.prepare("UPDATE rate_limits SET count = count + 1 WHERE key = ?")
    .bind(key).run();
  return true;
}

function publicUser(row) {
  return {
    id: row.id,
    username: row.username,
    displayName: row.display_name,
    bio: row.bio,
    createdAt: row.created_at,
  };
}

async function audit(env, actorId, action, targetType, targetId, details = "") {
  await env.DB.prepare(
    "INSERT INTO audit_log(actor_id, action, target_type, target_id, details, created_at) " +
    "VALUES(?, ?, ?, ?, ?, ?)",
  ).bind(actorId, action, targetType, targetId, details, nowIso()).run();
}

function getUserPart(request) {
  return request.headers.get("CF-Connecting-IP") || "unknown";
}

async function getGamePlayers(env, gameId, activeSince) {
  const result = await env.DB.prepare(
    "SELECT gp.user_id, u.display_name, u.avatar_color, gp.x, gp.y, gp.z, gp.yaw " +
    "FROM game_players gp JOIN users u ON u.id = gp.user_id " +
    "WHERE gp.game_id = ? AND gp.last_seen_at >= ? ORDER BY gp.user_id",
  ).bind(gameId, activeSince).all();
  return result.results.map((row) => ({
    userId: row.user_id,
    displayName: row.display_name,
    avatarColor: row.avatar_color,
    x: row.x,
    y: row.y,
    z: row.z,
    yaw: row.yaw,
  }));
}

export default {
  async fetch(request, env) {
    if (request.method === "OPTIONS") {
      return new Response(null, { status: 204, headers: corsHeaders });
    }

    const url = new URL(request.url);
    const path = url.pathname;
    const method = request.method;

    if (method === "GET" && path === "/assets/") {
      return error(404, "Asset key is required");
    }
    if (method === "GET" && path.startsWith("/assets/") && env.ASSETS) {
      const key = decodeURIComponent(path.slice("/assets/".length));
      const object = await env.ASSETS.get(key);
      if (!object) return error(404, "Asset not found");
      const headers = new Headers(corsHeaders);
      object.writeHttpMetadata(headers);
      headers.set("etag", object.httpEtag);
      return new Response(object.body, { headers });
    }

    if (method === "GET" && path === "/health") {
      return success({ status: "ok", service: "klyro-backend", time: nowIso() });
    }
    if (method === "GET" && path === "/") {
      return success({ name: "Klyro Backend", version: "1.0.0", docs: "/api/v1" });
    }
    if (method === "GET" && path === "/api/v1") {
      return success({
        auth: ["/api/v1/auth/signup", "/api/v1/auth/login", "/api/v1/auth/logout"],
        users: "/api/v1/users",
        games: "/api/v1/games",
        gameRooms: {
          join: "/api/v1/games/:id/join",
          sync: "/api/v1/games/:id/sync",
          leave: "/api/v1/games/:id/leave",
        },
        assets: "/api/v1/assets",
        assetUpload: "/api/v1/assets/:id/upload",
        friends: "/api/v1/friends",
        groups: "/api/v1/groups",
        messages: "/api/v1/messages",
        economy: "/api/v1/economy",
        moderation: "/api/v1/reports",
        antiCheat: "/api/v1/anticheat/events",
        antiCheatDevice: "/api/v1/anticheat/device-id",
        antiCheatDevices: "/api/v1/admin/anticheat/devices",
        sanctions: "/api/v1/moderation/me",
      });
    }

    if (method === "POST" && path === "/api/v1/auth/signup") {
      if (!(await rateLimit(env, `signup:${getUserPart(request)}`, 5, 3600))) {
        return error(429, "Too many signup attempts");
      }
      const body = await readJson(request);
      if (!body || !body.username || !body.password) return error(400, "username and password are required");
      if (!validUsername(body.username)) return error(400, "Invalid username");
      if (typeof body.password !== "string" || body.password.length < 8 || body.password.length > 128) {
        return error(400, "Password must be 8-128 characters");
      }
      const displayName = body.displayName ?? body.username;
      if (!validDisplayName(displayName)) return error(400, "Invalid display name");
      const salt = randomHex(16);
      const hash = await pbkdf2(body.password, salt);
      try {
        const result = await env.DB.prepare(
          "INSERT INTO users(username, display_name, password_salt, password_hash, bio, created_at) " +
          "VALUES(?, ?, ?, ?, '', ?)",
        ).bind(body.username, displayName, salt, hash, nowIso()).run();
        const id = result.meta.last_row_id;
        const row = await env.DB.prepare(
          "SELECT id, username, display_name, bio, created_at FROM users WHERE id = ?",
        ).bind(id).first();
        return success(publicUser(row), 201);
      } catch (exception) {
        if (String(exception).includes("UNIQUE")) return error(409, "Username already exists");
        return error(500, "Could not create user");
      }
    }

    if (method === "POST" && path === "/api/v1/auth/login") {
      if (!(await rateLimit(env, `login:${getUserPart(request)}`, 10, 60))) {
        return error(429, "Too many login attempts");
      }
      const body = await readJson(request);
      if (!body || !body.username || !body.password) return error(400, "username and password are required");
      const row = await env.DB.prepare(
        "SELECT id, username, display_name, bio, avatar_color, status, balance, role, created_at, password_salt, password_hash " +
        "FROM users WHERE username = ?",
      ).bind(body.username).first();
      if (!row || !(await verifyPassword(body.password, row.password_salt, row.password_hash))) {
        return error(401, "Invalid credentials");
      }
      const ban = await env.DB.prepare(
        "SELECT reason, expires_at FROM moderation_actions " +
        "WHERE target_user_id = ? AND action = 'ban' AND revoked_at IS NULL " +
        "AND (expires_at IS NULL OR expires_at > ?) ORDER BY id DESC LIMIT 1",
      ).bind(row.id, nowIso()).first();
      if (ban) {
        return jsonResponse({
          error: "Account is banned",
          reason: ban.reason,
          expiresAt: ban.expires_at,
        }, 403);
      }
      const token = randomHex(32);
      const tokenHash = await sha256(token);
      const now = nowIso();
      const expires = new Date(Date.now() + 30 * 24 * 60 * 60 * 1000).toISOString();
      await env.DB.batch([
        env.DB.prepare("DELETE FROM sessions WHERE expires_at <= ?").bind(now),
        env.DB.prepare(
          "INSERT INTO sessions(token_hash, user_id, expires_at, created_at) VALUES(?, ?, ?, ?)",
        ).bind(tokenHash, row.id, expires, now),
        env.DB.prepare("UPDATE users SET status = 'online' WHERE id = ?").bind(row.id),
      ]);
      await audit(env, row.id, "login", "user", row.id);
      return success({
        id: row.id,
        username: row.username,
        displayName: row.display_name,
        bio: row.bio,
        avatarColor: row.avatar_color,
        status: "online",
        balance: row.balance,
        role: row.role,
        createdAt: row.created_at,
        token,
      });
    }

    if (method === "POST" && path === "/api/v1/auth/logout") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const tokenHash = await sha256(bearer(request));
      await env.DB.batch([
        env.DB.prepare("DELETE FROM sessions WHERE token_hash = ?").bind(tokenHash),
        env.DB.prepare("UPDATE users SET status = 'offline' WHERE id = ?").bind(auth.id),
      ]);
      return success({ message: "Logged out" });
    }

    if (method === "POST" && path === "/api/v1/auth/logout-all") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      await env.DB.batch([
        env.DB.prepare("DELETE FROM sessions WHERE user_id = ?").bind(auth.id),
        env.DB.prepare("UPDATE users SET status = 'offline' WHERE id = ?").bind(auth.id),
      ]);
      return success({ message: "Logged out everywhere" });
    }

    if (method === "POST" && path === "/api/v1/auth/change-password") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const body = await readJson(request);
      if (!body || !body.currentPassword || !body.newPassword) {
        return error(400, "currentPassword and newPassword are required");
      }
      if (body.newPassword.length < 8 || body.newPassword.length > 128) {
        return error(400, "Password must be 8-128 characters");
      }
      const row = await env.DB.prepare(
        "SELECT password_salt, password_hash FROM users WHERE id = ?",
      ).bind(auth.id).first();
      if (!row || !(await verifyPassword(body.currentPassword, row.password_salt, row.password_hash))) {
        return error(401, "Invalid credentials");
      }
      const salt = randomHex(16);
      const hash = await pbkdf2(body.newPassword, salt);
      await env.DB.batch([
        env.DB.prepare("UPDATE users SET password_salt = ?, password_hash = ? WHERE id = ?")
          .bind(salt, hash, auth.id),
        env.DB.prepare("DELETE FROM sessions WHERE user_id = ?").bind(auth.id),
      ]);
      return success({ message: "Password changed; please log in again" });
    }

    if (method === "GET" && path === "/api/v1/users/me") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const row = await env.DB.prepare(
        "SELECT id, username, display_name, bio, avatar_color, status, balance, role, created_at FROM users WHERE id = ?",
      ).bind(auth.id).first();
      if (!row) return error(404, "User not found");
      return success({
        id: row.id, username: row.username, displayName: row.display_name,
        bio: row.bio, status: row.status, balance: row.balance, role: row.role,
        avatarColor: row.avatar_color,
        createdAt: row.created_at,
      });
    }

    if (method === "GET" && path === "/api/v1/users") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const search = url.searchParams.get("search") || "";
      const limit = Math.min(100, Math.max(1, Number(url.searchParams.get("limit") || 20)));
      const pattern = `%${search}%`;
      const result = await env.DB.prepare(
        "SELECT id, username, display_name, bio, created_at FROM users " +
        "WHERE username LIKE ? OR display_name LIKE ? LIMIT ?",
      ).bind(pattern, pattern, limit).all();
      return success({ users: result.results.map(publicUser) });
    }

    const userMatch = path.match(/^\/api\/v1\/users\/(\d+)$/);
    if (userMatch && (method === "GET" || method === "PATCH")) {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const id = Number(userMatch[1]);
      if (method === "GET") {
        const row = await env.DB.prepare(
          "SELECT id, username, display_name, bio, created_at FROM users WHERE id = ?",
        ).bind(id).first();
        return row ? success(publicUser(row)) : error(404, "User not found");
      }
      if (auth.id !== id && auth.role !== "admin") return error(403, "Cannot modify this user");
      const body = await readJson(request);
      if (!body) return error(400, "Invalid JSON");
      if (body.avatarColor !== undefined &&
          !["blue", "purple", "green", "red"].includes(body.avatarColor)) {
        return error(400, "Invalid avatar color");
      }
      if (body.displayName !== undefined) {
        if (!validDisplayName(body.displayName)) return error(400, "Invalid display name");
        await env.DB.prepare("UPDATE users SET display_name = ? WHERE id = ?").bind(body.displayName, id).run();
      }
      if (body.bio !== undefined) {
        if (!validText(body.bio, 500)) return error(400, "Bio must be at most 500 characters");
        await env.DB.prepare("UPDATE users SET bio = ? WHERE id = ?").bind(body.bio, id).run();
      }
      if (body.avatarColor !== undefined) {
        await env.DB.prepare("UPDATE users SET avatar_color = ? WHERE id = ?")
          .bind(body.avatarColor, id).run();
      }
      const row = await env.DB.prepare(
        "SELECT id, username, display_name, bio, avatar_color, created_at FROM users WHERE id = ?",
      ).bind(id).first();
      return row ? success({ ...publicUser(row), avatarColor: row.avatar_color }) : error(404, "User not found");
    }

    if (path === "/api/v1/discovery" && method === "GET") {
      const limit = Math.min(20, Math.max(1, Number(url.searchParams.get("limit") || 10)));
      const featured = await env.DB.prepare(
        "SELECT g.id, g.owner_id, g.name, g.description, g.genre, g.visits, " +
        "u.display_name AS creator_name " +
        "FROM games g JOIN users u ON u.id = g.owner_id " +
        "WHERE g.is_private = 0 AND g.is_featured = 1 " +
        "ORDER BY g.visits DESC LIMIT ?",
      ).bind(limit).all();
      const trending = await env.DB.prepare(
        "SELECT g.id, g.owner_id, g.name, g.description, g.genre, g.visits, " +
        "u.display_name AS creator_name, " +
        "(SELECT COUNT(*) FROM game_visits gv " +
        " WHERE gv.game_id = g.id AND gv.visited_at >= strftime('%Y-%m-%dT%H:%M:%fZ', 'now', '-7 days')) AS weekly_visits " +
        "FROM games g JOIN users u ON u.id = g.owner_id " +
        "WHERE g.is_private = 0 " +
        "ORDER BY weekly_visits DESC, g.visits DESC LIMIT ?",
      ).bind(limit).all();
      return success({
        featured: featured.results.map((row) => ({
          id: row.id,
          ownerId: row.owner_id,
          name: row.name,
          description: row.description,
          genre: row.genre,
          visits: row.visits,
          creatorName: row.creator_name,
        })),
        trending: trending.results.map((row) => ({
          id: row.id,
          ownerId: row.owner_id,
          name: row.name,
          description: row.description,
          genre: row.genre,
          visits: row.visits,
          weeklyVisits: row.weekly_visits,
          creatorName: row.creator_name,
        })),
      });
    }

    if (path === "/api/v1/games" && (method === "GET" || method === "POST")) {
      if (method === "GET") {
        const search = url.searchParams.get("search") || "";
        const limit = Math.min(100, Math.max(1, Number(url.searchParams.get("limit") || 20)));
        const auth = await requireAuth(request, env);
        const result = await env.DB.prepare(
          "SELECT id, owner_id, name, description, genre, is_private, max_players, visits, " +
          "(SELECT COUNT(*) FROM game_players gp WHERE gp.game_id = games.id " +
          "AND gp.last_seen_at >= strftime('%Y-%m-%dT%H:%M:%fZ', 'now', '-15 seconds')) AS playing, " +
          "(SELECT COALESCE(AVG(rating), 0) FROM game_ratings WHERE game_id = games.id) AS average_rating, " +
          "(SELECT COUNT(*) FROM game_ratings WHERE game_id = games.id) AS rating_count, " +
          "CASE WHEN ? > 0 THEN (SELECT COUNT(*) FROM game_favorites WHERE game_id = games.id AND user_id = ?) ELSE 0 END AS is_favorite, " +
          "is_featured, " +
          "(SELECT display_name FROM users WHERE users.id = games.owner_id) AS creator_name, " +
          "(SELECT COUNT(*) FROM game_visits gv WHERE gv.game_id = games.id " +
          "AND gv.visited_at >= strftime('%Y-%m-%dT%H:%M:%fZ', 'now', '-7 days')) AS weekly_visits, " +
          "icon_url, place_url, created_at, updated_at FROM games " +
          "WHERE is_private = 0 AND name LIKE ? ORDER BY playing DESC, visits DESC LIMIT ?",
        ).bind(auth ? auth.id : 0, auth ? auth.id : 0, `%${search}%`, limit).all();
        return success({ games: result.results.map((row) => ({
          id: row.id, ownerId: row.owner_id, name: row.name, description: row.description,
          genre: row.genre, isPrivate: !!row.is_private, maxPlayers: row.max_players,
          visits: row.visits, playing: row.playing, iconUrl: row.icon_url,
          averageRating: Number(row.average_rating || 0),
          ratingCount: row.rating_count || 0,
          isFavorite: !!row.is_favorite,
          creatorName: row.creator_name || "",
          isFeatured: !!row.is_featured,
          weeklyVisits: row.weekly_visits || 0,
          placeUrl: row.place_url, createdAt: row.created_at, updatedAt: row.updated_at,
        })) });
      }
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const body = await readJson(request);
      if (!body || !validText(body.name, 100, false) || !validText(body.description || "", 2000)) {
        return error(400, "Invalid game fields");
      }
      const iconUrl = body.iconUrl || "";
      const placeUrl = body.placeUrl || "";
      const maxPlayers = body.maxPlayers ?? 50;
      if (!validHttpUrl(iconUrl) || !validHttpUrl(placeUrl) || maxPlayers < 1 || maxPlayers > 200) {
        return error(400, "Invalid game fields");
      }
      const now = nowIso();
      const result = await env.DB.prepare(
        "INSERT INTO games(owner_id, name, description, genre, is_private, max_players, icon_url, place_url, created_at, updated_at) " +
        "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
      ).bind(auth.id, body.name, body.description || "", body.genre || "All", body.isPrivate ? 1 : 0,
        maxPlayers, iconUrl, placeUrl, now, now).run();
      const id = result.meta.last_row_id;
      return success({
        id, ownerId: auth.id, name: body.name, description: body.description || "",
        genre: body.genre || "All", isPrivate: !!body.isPrivate, maxPlayers, visits: 0,
        playing: 0, iconUrl, placeUrl, createdAt: now, updatedAt: now,
      }, 201);
    }

    const gameRatingMatch = path.match(/^\/api\/v1\/games\/(\d+)\/rating$/);
    if (gameRatingMatch && method === "POST") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const body = await readJson(request);
      if (!body || !Number.isInteger(body.rating) || body.rating < 1 || body.rating > 5) {
        return error(400, "Rating must be an integer from 1 to 5");
      }
      const gameId = Number(gameRatingMatch[1]);
      const game = await env.DB.prepare("SELECT id FROM games WHERE id = ?").bind(gameId).first();
      if (!game) return error(404, "Game not found");
      await env.DB.prepare(
        "INSERT INTO game_ratings(game_id, user_id, rating, updated_at) VALUES(?, ?, ?, ?) " +
        "ON CONFLICT(game_id, user_id) DO UPDATE SET rating = excluded.rating, updated_at = excluded.updated_at",
      ).bind(gameId, auth.id, body.rating, nowIso()).run();
      const summary = await env.DB.prepare(
        "SELECT COALESCE(AVG(rating), 0) AS average_rating, COUNT(*) AS rating_count " +
        "FROM game_ratings WHERE game_id = ?",
      ).bind(gameId).first();
      return success({
        gameId,
        rating: body.rating,
        averageRating: Number(summary.average_rating || 0),
        ratingCount: summary.rating_count || 0,
      });
    }

    const gameFavoriteMatch = path.match(/^\/api\/v1\/games\/(\d+)\/favorite$/);
    if (gameFavoriteMatch && method === "POST") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const gameId = Number(gameFavoriteMatch[1]);
      const game = await env.DB.prepare("SELECT id FROM games WHERE id = ?").bind(gameId).first();
      if (!game) return error(404, "Game not found");
      const existing = await env.DB.prepare(
        "SELECT 1 FROM game_favorites WHERE game_id = ? AND user_id = ?",
      ).bind(gameId, auth.id).first();
      if (existing) {
        await env.DB.prepare(
          "DELETE FROM game_favorites WHERE game_id = ? AND user_id = ?",
        ).bind(gameId, auth.id).run();
      } else {
        await env.DB.prepare(
          "INSERT INTO game_favorites(game_id, user_id, created_at) VALUES(?, ?, ?)",
        ).bind(gameId, auth.id, nowIso()).run();
      }
      return success({ gameId, isFavorite: !existing });
    }

    const gameProjectMatch = path.match(/^\/api\/v1\/games\/(\d+)\/project$/);
    if (gameProjectMatch && (method === "GET" || method === "PUT")) {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const gameId = Number(gameProjectMatch[1]);
      const game = await env.DB.prepare(
        "SELECT owner_id, is_private FROM games WHERE id = ?",
      ).bind(gameId).first();
      if (!game || (game.is_private && game.owner_id !== auth.id &&
          auth.role !== "admin")) {
        return error(404, "Game not found");
      }

      if (method === "GET") {
        const row = await env.DB.prepare(
          "SELECT project_json, updated_at FROM game_projects WHERE game_id = ?",
        ).bind(gameId).first();
        if (!row) return error(404, "Game project not found");
        let project;
        try {
          project = JSON.parse(row.project_json);
        } catch {
          return error(500, "Stored game project is invalid");
        }
        return success({ project, updatedAt: row.updated_at });
      }

      if (game.owner_id !== auth.id && auth.role !== "admin") {
        return error(403, "Cannot edit this game");
      }
      const contentLength = Number(request.headers.get("Content-Length") || 0);
      if (Number.isFinite(contentLength) && contentLength > 270000) {
        return error(413, "Studio project exceeds the 256 KB limit");
      }
      const body = await readJson(request);
      if (!body || !validStudioProject(body.project)) {
        return error(400, "Invalid Studio project");
      }
      const projectJson = JSON.stringify(body.project);
      if (new TextEncoder().encode(projectJson).length > 262144) {
        return error(413, "Studio project exceeds the 256 KB limit");
      }
      const updatedAt = nowIso();
      await env.DB.prepare(
        "INSERT INTO game_projects(game_id, project_json, updated_at) VALUES(?, ?, ?) " +
        "ON CONFLICT(game_id) DO UPDATE SET project_json = excluded.project_json, " +
        "updated_at = excluded.updated_at",
      ).bind(gameId, projectJson, updatedAt).run();
      return success({ message: "Project saved", updatedAt });
    }

    const gameMatch = path.match(/^\/api\/v1\/games\/(\d+)$/);
    if (gameMatch && (method === "GET" || method === "PATCH" || method === "DELETE")) {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const id = Number(gameMatch[1]);
      const row = await env.DB.prepare(
        "SELECT id, owner_id, name, description, genre, is_private, max_players, visits, playing, " +
        "icon_url, place_url, created_at, updated_at FROM games WHERE id = ?",
      ).bind(id).first();
      if (!row) return error(404, "Game not found");
      if (row.is_private && row.owner_id !== auth.id && auth.role !== "admin") return error(404, "Game not found");
      if (method === "DELETE") {
        if (row.owner_id !== auth.id && auth.role !== "admin") return error(403, "Cannot delete this game");
        await env.DB.prepare("DELETE FROM games WHERE id = ?").bind(id).run();
        return success({ message: "Game deleted" });
      }
      if (method === "PATCH") {
        if (row.owner_id !== auth.id && auth.role !== "admin") {
          return error(403, "Cannot edit this game");
        }
        const body = await readJson(request);
        const description = body && body.description !== undefined
          ? body.description
          : "";
        if (!body || !validText(body.name, 100, false) ||
            !validText(description, 2000)) {
          return error(400, "Invalid game fields");
        }
        const updatedAt = nowIso();
        await env.DB.prepare(
          "UPDATE games SET name = ?, description = ?, updated_at = ? WHERE id = ?",
        ).bind(body.name, description, updatedAt, id).run();
        return success({ message: "Game updated", updatedAt });
      }
      return success({
        id: row.id, ownerId: row.owner_id, name: row.name, description: row.description,
        genre: row.genre, isPrivate: !!row.is_private, maxPlayers: row.max_players,
        visits: row.visits, playing: row.playing, iconUrl: row.icon_url,
        placeUrl: row.place_url, createdAt: row.created_at, updatedAt: row.updated_at,
      });
    }

    const visitMatch = path.match(/^\/api\/v1\/games\/(\d+)\/visit$/);
    if (visitMatch && method === "POST") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (!(await rateLimit(env, `game_visit:${auth.id}`, 60, 60))) {
        return error(429, "Too many visit requests");
      }
      const restriction = await env.DB.prepare(
        "SELECT 1 FROM moderation_actions WHERE target_user_id = ? " +
        "AND action = 'game_restriction' AND revoked_at IS NULL " +
        "AND (expires_at IS NULL OR expires_at > ?) LIMIT 1",
      ).bind(auth.id, nowIso()).first();
      if (restriction) return error(403, "Game access is restricted");
      const id = Number(visitMatch[1]);
      const game = await env.DB.prepare("SELECT owner_id, is_private FROM games WHERE id = ?").bind(id).first();
      if (!game) return error(404, "Game not found");
      if (game.is_private && game.owner_id !== auth.id) return error(404, "Game not found");
      await env.DB.batch([
        env.DB.prepare(
          "INSERT INTO game_visits(user_id, game_id, visited_at) VALUES(?, ?, ?) " +
          "ON CONFLICT(user_id, game_id) DO UPDATE SET visited_at = excluded.visited_at",
        ).bind(auth.id, id, nowIso()),
        env.DB.prepare("UPDATE games SET visits = visits + 1 WHERE id = ?").bind(id),
      ]);
      const server = await env.DB.prepare(
        "SELECT id, address, port, max_players, player_count FROM game_servers " +
        "WHERE game_id = ? AND status = 'running' AND player_count < max_players " +
        "ORDER BY player_count DESC LIMIT 1",
      ).bind(id).first();
      return success({
        gameId: id,
        server: server ? {
          id: server.id, address: server.address, port: server.port,
          maxPlayers: server.max_players, playerCount: server.player_count,
        } : null,
        ...(server ? {} : { message: "No available server" }),
      });
    }

    const joinMatch = path.match(/^\/api\/v1\/games\/(\d+)\/join$/);
    if (joinMatch && method === "POST") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (!(await rateLimit(env, `game_join:${auth.id}`, 30, 60))) {
        return error(429, "Too many game joins");
      }
      const restriction = await env.DB.prepare(
        "SELECT 1 FROM moderation_actions WHERE target_user_id = ? " +
        "AND action = 'game_restriction' AND revoked_at IS NULL " +
        "AND (expires_at IS NULL OR expires_at > ?) LIMIT 1",
      ).bind(auth.id, nowIso()).first();
      if (restriction) return error(403, "Game access is restricted");

      const gameId = Number(joinMatch[1]);
      const game = await env.DB.prepare(
        "SELECT owner_id, is_private, max_players FROM games WHERE id = ?",
      ).bind(gameId).first();
      if (!game || (game.is_private && game.owner_id !== auth.id)) {
        return error(404, "Game not found");
      }

      const now = nowIso();
      const activeSince = activeGameSince();
      await env.DB.prepare(
        "DELETE FROM game_players WHERE game_id = ? AND last_seen_at < ?",
      ).bind(gameId, activeSince).run();
      const joined = await env.DB.prepare(
        "INSERT INTO game_players(game_id, user_id, x, y, z, yaw, last_seen_at) " +
        "SELECT ?, ?, 0, 0, 9, 0, ? WHERE " +
        "EXISTS (SELECT 1 FROM game_players WHERE game_id = ? AND user_id = ?) OR " +
        "(SELECT COUNT(*) FROM game_players WHERE game_id = ? AND last_seen_at >= ?) < ? " +
        "ON CONFLICT(game_id, user_id) DO UPDATE SET " +
        "x = 0, y = 0, z = 9, yaw = 0, last_seen_at = excluded.last_seen_at",
      ).bind(gameId, auth.id, now, gameId, auth.id, gameId, activeSince, game.max_players).run();
      if (!joined.meta.changes) return error(409, "Game server is full");

      await env.DB.batch([
        env.DB.prepare(
          "INSERT INTO game_visits(user_id, game_id, visited_at) VALUES(?, ?, ?) " +
          "ON CONFLICT(user_id, game_id) DO UPDATE SET visited_at = excluded.visited_at",
        ).bind(auth.id, gameId, now),
        env.DB.prepare("UPDATE games SET visits = visits + 1 WHERE id = ?").bind(gameId),
      ]);
      const players = await getGamePlayers(env, gameId, activeSince);
      return success({
        gameId,
        server: { id: gameId, maxPlayers: game.max_players, playerCount: players.length },
        players,
      });
    }

    const syncMatch = path.match(/^\/api\/v1\/games\/(\d+)\/sync$/);
    if (syncMatch && method === "POST") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (!(await rateLimit(env, `game_sync:${auth.id}`, 180, 60))) {
        return error(429, "Too many game updates");
      }
      const body = await readJson(request);
      if (!body || typeof body !== "object" || Array.isArray(body) ||
          ![body.x, body.y, body.z, body.yaw].every(Number.isFinite)) {
        return error(400, "Player position is required");
      }
      if (Math.abs(body.x) > 10000 || body.y < -100 || body.y > 1000 ||
          Math.abs(body.z) > 10000 || Math.abs(body.yaw) > 7) {
        return error(400, "Player position is out of range");
      }

      const gameId = Number(syncMatch[1]);
      const restriction = await env.DB.prepare(
        "SELECT 1 FROM moderation_actions WHERE target_user_id = ? " +
        "AND action = 'game_restriction' AND revoked_at IS NULL " +
        "AND (expires_at IS NULL OR expires_at > ?) LIMIT 1",
      ).bind(auth.id, nowIso()).first();
      if (restriction) {
        await env.DB.prepare(
          "DELETE FROM game_players WHERE game_id = ? AND user_id = ?",
        ).bind(gameId, auth.id).run();
        return error(403, "Game access is restricted");
      }
      const result = await env.DB.prepare(
        "UPDATE game_players SET x = ?, y = ?, z = ?, yaw = ?, last_seen_at = ? " +
        "WHERE game_id = ? AND user_id = ?",
      ).bind(body.x, body.y, body.z, body.yaw, nowIso(), gameId, auth.id).run();
      if (!result.meta.changes) return error(409, "Join the game server before syncing");

      return success({
        gameId,
        players: await getGamePlayers(env, gameId, activeGameSince()),
      });
    }

    const leaveMatch = path.match(/^\/api\/v1\/games\/(\d+)\/leave$/);
    if (leaveMatch && method === "POST") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const gameId = Number(leaveMatch[1]);
      await env.DB.prepare(
        "DELETE FROM game_players WHERE game_id = ? AND user_id = ?",
      ).bind(gameId, auth.id).run();
      return success({ gameId });
    }

    if (path === "/api/v1/assets" && (method === "GET" || method === "POST")) {
      if (method === "GET") {
        const type = url.searchParams.get("type") || "";
        const query = type
          ? "SELECT id, creator_id, name, description, asset_type, content_url, price, state, created_at " +
            "FROM assets WHERE state = 'approved' AND asset_type = ? ORDER BY id DESC"
          : "SELECT id, creator_id, name, description, asset_type, content_url, price, state, created_at " +
            "FROM assets WHERE state = 'approved' ORDER BY id DESC";
        const stmt = env.DB.prepare(query);
        const result = type ? await stmt.bind(type).all() : await stmt.all();
        return success({ assets: result.results.map((row) => ({
          id: row.id, creatorId: row.creator_id, name: row.name, description: row.description,
          assetType: row.asset_type, contentUrl: row.content_url, price: row.price,
          state: row.state, createdAt: row.created_at,
        })) });
      }
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const body = await readJson(request);
      if (!body || !validText(body.name, 100, false) || !validText(body.assetType, 50, false)) {
        return error(400, "name and assetType are required");
      }
      const description = body.description || "";
      const contentUrl = body.contentUrl || "";
      const price = body.price ?? 0;
      if (!validText(description, 2000) || !validHttpUrl(contentUrl) ||
          !Number.isInteger(price) || price < 0 || price > 100000000) {
        return error(400, "Invalid asset fields");
      }
      const result = await env.DB.prepare(
        "INSERT INTO assets(creator_id, name, description, asset_type, content_url, price, state, created_at) " +
        "VALUES(?, ?, ?, ?, ?, ?, 'pending', ?)",
      ).bind(auth.id, body.name, description, body.assetType, contentUrl, price, nowIso()).run();
      return success({ id: result.meta.last_row_id, state: "pending" }, 201);
    }

    const assetUploadMatch = path.match(/^\/api\/v1\/assets\/(\d+)\/upload$/);
    if (assetUploadMatch && method === "POST") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (!(await rateLimit(env, `asset_upload:${auth.id}`, 20, 3600))) {
        return error(429, "Too many asset uploads");
      }
      if (!env.ASSETS) return error(503, "R2 asset storage is not configured");
      const id = Number(assetUploadMatch[1]);
      const asset = await env.DB.prepare("SELECT creator_id FROM assets WHERE id = ?").bind(id).first();
      if (!asset) return error(404, "Asset not found");
      if (asset.creator_id !== auth.id && auth.role !== "admin") return error(403, "Cannot modify this asset");
      const key = `assets/${id}/${randomHex(16)}`;
      await env.ASSETS.put(key, request.body, {
        httpMetadata: { contentType: request.headers.get("Content-Type") || "application/octet-stream" },
      });
      const contentUrl = `${env.ASSET_BASE_URL.replace(/\/$/, "")}/${key}`;
      await env.DB.prepare("UPDATE assets SET content_url = ? WHERE id = ?").bind(contentUrl, id).run();
      return success({ id, contentUrl }, 200);
    }

    const purchaseMatch = path.match(/^\/api\/v1\/assets\/(\d+)\/purchase$/);
    if (purchaseMatch && method === "POST") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const id = Number(purchaseMatch[1]);
      const asset = await env.DB.prepare("SELECT price, state FROM assets WHERE id = ?").bind(id).first();
      if (!asset) return error(404, "Asset not found");
      if (asset.state !== "approved") return error(400, "Asset is not for sale");
      const user = await env.DB.prepare("SELECT balance FROM users WHERE id = ?").bind(auth.id).first();
      if (!user) return error(404, "User not found");
      if (asset.price > user.balance) return error(402, "Insufficient balance");
      const owned = await env.DB.prepare(
        "SELECT 1 FROM inventory WHERE user_id = ? AND asset_id = ?",
      ).bind(auth.id, id).first();
      if (owned) return error(409, "Asset already owned");
      await env.DB.batch([
        env.DB.prepare("UPDATE users SET balance = balance - ? WHERE id = ?").bind(asset.price, auth.id),
        env.DB.prepare("INSERT INTO inventory(user_id, asset_id, acquired_at) VALUES(?, ?, ?)")
          .bind(auth.id, id, nowIso()),
        env.DB.prepare("INSERT INTO transactions(user_id, amount, kind, reference, created_at) VALUES(?, ?, 'purchase', ?, ?)")
          .bind(auth.id, -asset.price, String(id), nowIso()),
      ]);
      return success({ message: "Asset purchased" });
    }

    if (method === "GET" && path === "/api/v1/inventory") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const result = await env.DB.prepare(
        "SELECT a.id, a.name, a.asset_type, a.content_url, a.price, i.acquired_at " +
        "FROM inventory i JOIN assets a ON a.id = i.asset_id WHERE i.user_id = ?",
      ).bind(auth.id).all();
      return success({ assets: result.results.map((row) => ({
        id: row.id, name: row.name, assetType: row.asset_type,
        contentUrl: row.content_url, price: row.price, acquiredAt: row.acquired_at,
      })) });
    }

    const friendMatch = path.match(/^\/api\/v1\/friends\/(\d+)(\/accept)?$/);
    if (friendMatch && method === "POST") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const otherId = Number(friendMatch[1]);
      if (friendMatch[2]) {
        const now = nowIso();
        const existing = await env.DB.prepare(
          "SELECT requester_id FROM friendships WHERE requester_id = ? AND addressee_id = ?",
        ).bind(otherId, auth.id).first();
        if (!existing) return error(404, "Friend request not found");
        await env.DB.prepare(
          "UPDATE friendships SET status = 'accepted', updated_at = ? " +
          "WHERE requester_id = ? AND addressee_id = ?",
        ).bind(now, otherId, auth.id).run();
        return success({ status: "accepted" });
      }
      if (otherId === auth.id) return error(400, "Cannot friend yourself");
      const user = await env.DB.prepare("SELECT id FROM users WHERE id = ?").bind(otherId).first();
      if (!user) return error(404, "User not found");
      const existing = await env.DB.prepare(
        "SELECT status FROM friendships WHERE " +
        "(requester_id = ? AND addressee_id = ?) OR (requester_id = ? AND addressee_id = ?) LIMIT 1",
      ).bind(auth.id, otherId, otherId, auth.id).first();
      if (existing) return success({ status: existing.status });
      await env.DB.prepare(
        "INSERT INTO friendships(requester_id, addressee_id, status, created_at, updated_at) " +
        "VALUES(?, ?, 'pending', ?, ?)",
      ).bind(auth.id, otherId, nowIso(), nowIso()).run();
      return success({ status: "pending" }, 201);
    }

    if (method === "GET" && path === "/api/v1/friends") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const result = await env.DB.prepare(
        "SELECT u.id, u.username, u.display_name, u.status " +
        "FROM friendships f JOIN users u ON u.id = CASE " +
        "WHEN f.requester_id = ? THEN f.addressee_id ELSE f.requester_id END " +
        "WHERE (f.requester_id = ? OR f.addressee_id = ?) AND f.status = 'accepted'",
      ).bind(auth.id, auth.id, auth.id).all();
      return success({ friends: result.results.map((row) => ({
        id: row.id, username: row.username, displayName: row.display_name, status: row.status,
      })) });
    }

    if (method === "GET" && path === "/api/v1/friends/requests") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const result = await env.DB.prepare(
        "SELECT u.id, u.username, u.display_name, f.created_at " +
        "FROM friendships f JOIN users u ON u.id = f.requester_id " +
        "WHERE f.addressee_id = ? AND f.status = 'pending' ORDER BY f.created_at",
      ).bind(auth.id).all();
      return success({ requests: result.results.map((row) => ({
        id: row.id, username: row.username, displayName: row.display_name,
        createdAt: row.created_at,
      })) });
    }

    if (path === "/api/v1/groups" && (method === "GET" || method === "POST")) {
      if (method === "GET") {
        const result = await env.DB.prepare(
          "SELECT id, owner_id, name, description, member_count, created_at " +
          "FROM groups_table ORDER BY member_count DESC LIMIT 100",
        ).all();
        return success({ groups: result.results.map((row) => ({
          id: row.id, ownerId: row.owner_id, name: row.name, description: row.description,
          memberCount: row.member_count, createdAt: row.created_at,
        })) });
      }
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const body = await readJson(request);
      if (!body || !validText(body.name, 100, false) || !validText(body.description || "", 2000)) {
        return error(400, "Invalid group fields");
      }
      const now = nowIso();
      try {
        const result = await env.DB.prepare(
          "INSERT INTO groups_table(owner_id, name, description, member_count, created_at) VALUES(?, ?, ?, 1, ?)",
        ).bind(auth.id, body.name, body.description || "", now).run();
        await env.DB.prepare(
          "INSERT INTO group_members(group_id, user_id, role, joined_at) VALUES(?, ?, 'owner', ?)",
        ).bind(result.meta.last_row_id, auth.id, now).run();
        return success({ id: result.meta.last_row_id, name: body.name }, 201);
      } catch {
        return error(409, "Group name already exists");
      }
    }

    const groupJoinMatch = path.match(/^\/api\/v1\/groups\/(\d+)\/join$/);
    if (groupJoinMatch && method === "POST") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const id = Number(groupJoinMatch[1]);
      const group = await env.DB.prepare("SELECT id FROM groups_table WHERE id = ?").bind(id).first();
      if (!group) return error(404, "Group not found");
      const existing = await env.DB.prepare(
        "SELECT 1 FROM group_members WHERE group_id = ? AND user_id = ?",
      ).bind(id, auth.id).first();
      if (existing) return success({ message: "Already a member" });
      await env.DB.batch([
        env.DB.prepare("INSERT INTO group_members(group_id, user_id, role, joined_at) VALUES(?, ?, 'member', ?)")
          .bind(id, auth.id, nowIso()),
        env.DB.prepare("UPDATE groups_table SET member_count = member_count + 1 WHERE id = ?").bind(id),
      ]);
      return success({ message: "Joined group" });
    }

    if (path === "/api/v1/messages" && (method === "GET" || method === "POST")) {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (method === "POST") {
        const restriction = await env.DB.prepare(
          "SELECT 1 FROM moderation_actions WHERE target_user_id = ? " +
          "AND action = 'chat_restriction' AND revoked_at IS NULL " +
          "AND (expires_at IS NULL OR expires_at > ?) LIMIT 1",
        ).bind(auth.id, nowIso()).first();
        if (restriction) return error(403, "Chat access is restricted");
        if (!(await rateLimit(env, `message:${auth.id}`, 30, 60))) {
          return error(429, "Too many messages");
        }
        const body = await readJson(request);
        if (!body || !validText(body.body, 4000, false)) {
          return error(400, "body is required");
        }
        const channel = body.channel || "global";
        if (channel.length > 100 ||
            (channel !== "global" && channel !== "direct" &&
             !channel.startsWith("group:") && !channel.startsWith("proximity:"))) {
          return error(400, "Invalid channel");
        }
        let recipientId = null;
        if (body.recipientId != null) {
          recipientId = Number(body.recipientId);
          if (!Number.isInteger(recipientId) || recipientId <= 0) {
            return error(400, "Invalid recipientId");
          }
          const recipient = await env.DB.prepare("SELECT 1 FROM users WHERE id = ?").bind(recipientId).first();
          if (!recipient) return error(404, "Recipient not found");
          if (recipientId === auth.id || channel !== "direct") {
            return error(400, "Direct messages require recipientId and channel=direct");
          }
        } else if (channel === "direct") {
          return error(400, "recipientId is required");
        }
        if (channel.startsWith("group:")) {
          const groupId = Number(channel.slice(6));
          if (!Number.isInteger(groupId)) return error(400, "Invalid channel");
          const member = await env.DB.prepare(
            "SELECT 1 FROM group_members WHERE group_id = ? AND user_id = ?",
          ).bind(groupId, auth.id).first();
          if (!member) return error(403, "Not a group member");
        }
        if (channel.startsWith("proximity:")) {
          const gameId = Number(channel.slice(10));
          if (!Number.isInteger(gameId) || gameId <= 0) return error(400, "Invalid channel");
          const activeSince = activeGameSince();
          const member = await env.DB.prepare(
            "SELECT 1 FROM game_players WHERE game_id = ? AND user_id = ? AND last_seen_at >= ?",
          ).bind(gameId, auth.id, activeSince).first();
          if (!member) return error(403, "Join the game server before using proximity chat");
        }
        const createdAt = nowIso();
        const result = await env.DB.prepare(
          "INSERT INTO messages(sender_id, recipient_id, channel, body, created_at) VALUES(?, ?, ?, ?, ?)",
        ).bind(auth.id, recipientId, channel, body.body, createdAt).run();
        return success({ id: result.meta.last_row_id, createdAt }, 201);
      }
      const channel = url.searchParams.get("channel") || "global";
      if (channel !== "global" && channel !== "direct" &&
          !channel.startsWith("group:") && !channel.startsWith("proximity:")) {
        return error(400, "Invalid channel");
      }
      if (channel.startsWith("group:")) {
        const groupId = Number(channel.slice(6));
        const member = await env.DB.prepare(
          "SELECT 1 FROM group_members WHERE group_id = ? AND user_id = ?",
        ).bind(groupId, auth.id).first();
        if (!member) return error(403, "Not a group member");
      }
      if (channel.startsWith("proximity:")) {
        const gameId = Number(channel.slice(10));
        if (!Number.isInteger(gameId) || gameId <= 0) return error(400, "Invalid channel");
        const activeSince = activeGameSince();
        const receiver = await env.DB.prepare(
        "SELECT x, y, z FROM game_players WHERE game_id = ? AND user_id = ? AND last_seen_at >= ?",
        ).bind(gameId, auth.id, activeSince).first();
        if (!receiver) return error(403, "Join the game server before using proximity chat");

        const result = await env.DB.prepare(
        "SELECT m.id, m.sender_id, u.display_name AS sender_name, m.recipient_id, m.channel, m.body, m.created_at, " +
        "gp.x, gp.y, gp.z FROM messages m " +
        "JOIN users u ON u.id = m.sender_id " +
        "LEFT JOIN game_players gp ON gp.game_id = ? AND gp.user_id = m.sender_id " +
        "WHERE m.channel = ? ORDER BY m.id DESC LIMIT 100",
        ).bind(gameId, channel).all();
        const proximityRadius = 30;
        const messages = result.results
        .filter((row) => row.x != null &&
          Math.sqrt((row.x - receiver.x) ** 2 +
                    (row.y - receiver.y) ** 2 +
                    (row.z - receiver.z) ** 2) <= proximityRadius)
        .reverse()
        .map((row) => ({
          id: row.id,
          senderId: row.sender_id,
          senderName: row.sender_name,
          recipientId: row.recipient_id,
          channel: row.channel,
          body: row.body,
          createdAt: row.created_at,
        }));
        return success({ messages });
      }
      const result = await env.DB.prepare(
        "SELECT m.id, m.sender_id, u.username AS sender_name, m.recipient_id, m.channel, m.body, m.created_at " +
        "FROM messages m JOIN users u ON u.id = m.sender_id " +
        "WHERE m.channel = ? AND (m.recipient_id IS NULL OR m.recipient_id = ? OR m.sender_id = ?) " +
        "ORDER BY m.id DESC LIMIT 100",
      ).bind(channel, auth.id, auth.id).all();
      const messages = result.results.reverse().map((row) => ({
        id: row.id,
        senderId: row.sender_id,
        senderName: row.sender_name,
        recipientId: row.recipient_id,
        channel: row.channel,
        body: row.body,
        createdAt: row.created_at,
      }));
      return success({ messages });
    }

    if (method === "GET" && path === "/api/v1/economy") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const user = await env.DB.prepare("SELECT balance FROM users WHERE id = ?").bind(auth.id).first();
      const result = await env.DB.prepare(
        "SELECT id, amount, kind, reference, created_at FROM transactions " +
        "WHERE user_id = ? ORDER BY id DESC LIMIT 100",
      ).bind(auth.id).all();
      return success({
        balance: user?.balance ?? 0,
        transactions: result.results.map((row) => ({
          id: row.id, amount: row.amount, kind: row.kind,
          reference: row.reference, createdAt: row.created_at,
        })),
      });
    }

    if (method === "GET" && path === "/api/v1/moderation/me") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      const result = await env.DB.prepare(
        "SELECT id, action, reason, expires_at, created_at FROM moderation_actions " +
        "WHERE target_user_id = ? AND revoked_at IS NULL " +
        "AND (expires_at IS NULL OR expires_at > ?) ORDER BY id DESC",
      ).bind(auth.id, nowIso()).all();
      return success({ actions: result.results.map((row) => ({
        id: row.id, action: row.action, reason: row.reason,
        expiresAt: row.expires_at, createdAt: row.created_at,
      })) });
    }

    if (method === "POST" && path === "/api/v1/anticheat/events") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (!(await rateLimit(env, `anticheat_event:${auth.id}`, 20, 60))) {
        return error(429, "Too many anti-cheat events");
      }
      const body = await readJson(request);
      if (!body || !["debugger_detected", "process_integrity_failed", "client_tampering",
        "suspicious_movement", "other"].includes(body.eventType) ||
        !validText(body.details ?? "", 1000)) {
        return error(400, "Invalid anti-cheat event");
      }
      let gameId = null;
      if (body.gameId != null) {
        if (!Number.isInteger(body.gameId) || body.gameId <= 0) return error(400, "Invalid gameId");
        gameId = body.gameId;
        const game = await env.DB.prepare("SELECT 1 FROM games WHERE id = ?").bind(gameId).first();
        if (!game) return error(404, "Game not found");
      }
      const result = await env.DB.prepare(
        "INSERT INTO anticheat_events(user_id, event_type, details, game_id, created_at) " +
        "VALUES(?, ?, ?, ?, ?)",
      ).bind(auth.id, body.eventType, body.details ?? "", gameId, nowIso()).run();
      return success({ id: result.meta.last_row_id, status: "open" }, 201);
    }

    if (method === "POST" && path === "/api/v1/anticheat/device-id") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (!env.DEVICE_ID_HMAC_SECRET || env.DEVICE_ID_HMAC_SECRET.length < 32 ||
          env.DEVICE_ID_HMAC_SECRET.length > 4096) {
        return error(503, "Device identifier reporting is not configured");
      }
      if (!(await rateLimit(env, `device_report:${auth.id}`, 24, 86400))) {
        return error(429, "Too many device identifier reports");
      }
      const body = await readJson(request);
      if (!body || !validText(body.hardwareId, 256, false)) {
        return error(400, "Invalid device identifier");
      }
      const deviceHash = await hmacSha256(env.DEVICE_ID_HMAC_SECRET, body.hardwareId);
      const now = nowIso();
      await env.DB.prepare(
        "INSERT INTO anticheat_device_ids(user_id, device_hash, first_seen_at, last_seen_at) " +
        "VALUES(?, ?, ?, ?) ON CONFLICT(user_id, device_hash) " +
        "DO UPDATE SET last_seen_at = excluded.last_seen_at",
      ).bind(auth.id, deviceHash, now, now).run();
      return success({ status: "recorded" }, 201);
    }

    if (method === "GET" && path === "/api/v1/admin/anticheat/devices") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (auth.role !== "admin") return error(403, "Admin access required");
      const result = await env.DB.prepare(
        "SELECT d.id, d.user_id, u.username, d.device_hash, d.first_seen_at, d.last_seen_at " +
        "FROM anticheat_device_ids d JOIN users u ON u.id = d.user_id " +
        "ORDER BY d.last_seen_at DESC LIMIT 100",
      ).all();
      return success({ devices: result.results.map((row) => ({
        id: row.id, userId: row.user_id, username: row.username, deviceHash: row.device_hash,
        firstSeenAt: row.first_seen_at, lastSeenAt: row.last_seen_at,
      })) });
    }

    if (method === "GET" && path === "/api/v1/admin/anticheat/events") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (auth.role !== "admin") return error(403, "Admin access required");
      const result = await env.DB.prepare(
        "SELECT e.id, e.user_id, u.username, e.event_type, e.details, e.game_id, " +
        "e.status, e.reviewed_by, e.reviewed_at, e.created_at " +
        "FROM anticheat_events e JOIN users u ON u.id = e.user_id " +
        "ORDER BY CASE e.status WHEN 'open' THEN 0 ELSE 1 END, e.id DESC LIMIT 100",
      ).all();
      return success({ events: result.results.map((row) => ({
        id: row.id, userId: row.user_id, username: row.username,
        eventType: row.event_type, details: row.details, gameId: row.game_id,
        status: row.status, reviewedBy: row.reviewed_by,
        reviewedAt: row.reviewed_at, createdAt: row.created_at,
      })) });
    }

    const anticheatReviewMatch = path.match(/^\/api\/v1\/admin\/anticheat\/events\/(\d+)\/review$/);
    if (method === "POST" && anticheatReviewMatch) {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (auth.role !== "admin") return error(403, "Admin access required");
      const body = await readJson(request);
      if (!body || !["confirmed", "dismissed"].includes(body.status)) {
        return error(400, "status must be confirmed or dismissed");
      }
      const eventId = Number(anticheatReviewMatch[1]);
      const reviewedAt = nowIso();
      const result = await env.DB.prepare(
        "UPDATE anticheat_events SET status = ?, reviewed_by = ?, reviewed_at = ? " +
        "WHERE id = ? AND status = 'open'",
      ).bind(body.status, auth.id, reviewedAt, eventId).run();
      if (!result.meta.changes) return error(404, "Open anti-cheat event not found");
      await audit(env, auth.id, `anticheat_event_${body.status}`, "anticheat_event", eventId);
      return success({ status: body.status, reviewedAt });
    }

    if (method === "GET" && path === "/api/v1/admin/moderation/actions") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (auth.role !== "admin") return error(403, "Admin access required");
      const result = await env.DB.prepare(
        "SELECT a.id, a.target_user_id, target.username AS target_username, " +
        "a.actor_id, actor.username AS actor_username, a.action, a.reason, " +
        "a.expires_at, a.revoked_at, a.created_at FROM moderation_actions a " +
        "JOIN users target ON target.id = a.target_user_id " +
        "JOIN users actor ON actor.id = a.actor_id ORDER BY a.id DESC LIMIT 100",
      ).all();
      return success({ actions: result.results.map((row) => ({
        id: row.id, targetUserId: row.target_user_id, targetUsername: row.target_username,
        actorId: row.actor_id, actorUsername: row.actor_username, action: row.action,
        reason: row.reason, expiresAt: row.expires_at, revokedAt: row.revoked_at,
        createdAt: row.created_at,
      })) });
    }

    if (method === "POST" && path === "/api/v1/admin/moderation/actions") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (auth.role !== "admin") return error(403, "Admin access required");
      const body = await readJson(request);
      const actions = ["warning", "chat_restriction", "game_restriction", "ban"];
      if (!body || !Number.isInteger(body.targetUserId) || body.targetUserId <= 0 ||
          !actions.includes(body.action) || !validText(body.reason, 500, false) ||
          (body.durationHours != null &&
            (!Number.isInteger(body.durationHours) || body.durationHours < 1 || body.durationHours > 8760))) {
        return error(400, "Invalid moderation action");
      }
      if (body.targetUserId === auth.id) return error(400, "Cannot moderate your own account");
      const target = await env.DB.prepare("SELECT 1 FROM users WHERE id = ?")
        .bind(body.targetUserId).first();
      if (!target) return error(404, "User not found");
      const createdAt = nowIso();
      const expiresAt = body.durationHours == null
        ? null
        : new Date(Date.now() + body.durationHours * 60 * 60 * 1000).toISOString();
      const insert = env.DB.prepare(
        "INSERT INTO moderation_actions(target_user_id, actor_id, action, reason, expires_at, created_at) " +
        "VALUES(?, ?, ?, ?, ?, ?)",
      ).bind(body.targetUserId, auth.id, body.action, body.reason, expiresAt, createdAt);
      let actionId;
      if (body.action === "ban") {
        const results = await env.DB.batch([
          insert,
          env.DB.prepare("DELETE FROM sessions WHERE user_id = ?").bind(body.targetUserId),
          env.DB.prepare("UPDATE users SET status = 'offline' WHERE id = ?").bind(body.targetUserId),
        ]);
        actionId = results[0].meta.last_row_id;
      } else {
        const result = await insert.run();
        actionId = result.meta.last_row_id;
      }
      await audit(env, auth.id, `moderation_${body.action}`, "user", body.targetUserId, body.reason);
      return success({
        id: actionId, targetUserId: body.targetUserId, action: body.action,
        reason: body.reason, expiresAt, createdAt,
      }, 201);
    }

    const revokeActionMatch = path.match(/^\/api\/v1\/admin\/moderation\/actions\/(\d+)\/revoke$/);
    if (method === "POST" && revokeActionMatch) {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (auth.role !== "admin") return error(403, "Admin access required");
      const actionId = Number(revokeActionMatch[1]);
      const revokedAt = nowIso();
      const result = await env.DB.prepare(
        "UPDATE moderation_actions SET revoked_at = ? WHERE id = ? AND revoked_at IS NULL " +
        "AND (expires_at IS NULL OR expires_at > ?)",
      ).bind(revokedAt, actionId, revokedAt).run();
      if (!result.meta.changes) return error(404, "Active moderation action not found");
      await audit(env, auth.id, "revoke_moderation_action", "moderation_action", actionId);
      return success({ status: "revoked", revokedAt });
    }

    if (method === "POST" && path === "/api/v1/reports") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (!(await rateLimit(env, `report:${auth.id}`, 5, 3600))) {
        return error(429, "Too many reports");
      }
      const body = await readJson(request);
      if (!body || body.targetType == null || body.targetId == null || body.reason == null) {
        return error(400, "targetType, targetId, and reason are required");
      }
      if (!["user", "game", "asset", "message"].includes(body.targetType) ||
          !Number.isInteger(body.targetId) || body.targetId <= 0 ||
          !validText(body.reason, 1000, false)) {
        return error(400, "Invalid report");
      }
      const duplicate = await env.DB.prepare(
        "SELECT 1 FROM reports WHERE reporter_id = ? AND target_type = ? AND target_id = ?",
      ).bind(auth.id, body.targetType, body.targetId).first();
      if (duplicate) return error(409, "Report already submitted");
      const result = await env.DB.prepare(
        "INSERT INTO reports(reporter_id, target_type, target_id, reason, status, created_at) " +
        "VALUES(?, ?, ?, ?, 'open', ?)",
      ).bind(auth.id, body.targetType, body.targetId, body.reason, nowIso()).run();
      return success({ id: result.meta.last_row_id, status: "open" }, 201);
    }

    if (method === "GET" && path === "/api/v1/admin/reports") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (auth.role !== "admin") return error(403, "Admin access required");
      const result = await env.DB.prepare(
        "SELECT id, reporter_id, target_type, target_id, reason, status, created_at " +
        "FROM reports ORDER BY id DESC",
      ).all();
      return success({ reports: result.results.map((row) => ({
        id: row.id, reporterId: row.reporter_id, targetType: row.target_type,
        targetId: row.target_id, reason: row.reason, status: row.status,
        createdAt: row.created_at,
      })) });
    }

    if (method === "POST" && path === "/api/v1/admin/reports/resolve") {
      const auth = await requireAuth(request, env);
      if (!auth) return error(401, "Authentication required");
      if (auth.role !== "admin") return error(403, "Admin access required");
      const body = await readJson(request);
      if (!body || body.id == null) return error(400, "id is required");
      const result = await env.DB.prepare(
        "UPDATE reports SET status = 'resolved' WHERE id = ?",
      ).bind(body.id).run();
      if (!result.meta.changes) return error(404, "Report not found");
      await audit(env, auth.id, "resolve_report", "report", body.id);
      return success({ status: "resolved" });
    }

    return error(404, "Not found");
  },
};
