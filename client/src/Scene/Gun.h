#pragma once

#include <algorithm>

class Gun
{
public:
    bool automatic = true;          // true = hold to keep firing, false = one shot per click
    float fireRate = 9.0f;          // shots per second
    float range = 300.0f;           // how far a bullet travels (units)
    float equipSpeed = 5.0f;        // how fast the gun is raised (bigger = faster)
    float recoilPerShot = 0.55f;    // how hard each shot kicks (0..1)
    float recoilRecovery = 9.0f;    // how fast the kick settles

    int magazineSize = 12;          // rounds the gun holds
    int reserve = 48;               // spare rounds you carry
    float reloadTime = 2.1f;        // seconds a reload takes

    Gun() { m_Ammo = magazineSize; }

    bool IsEquipped() const { return m_Equipped; }
    void ToggleEquip()
    {
        m_Equipped = !m_Equipped;
        m_Reloading = false;        // putting the gun away cancels a reload
    }

    float Raised() const { return m_Raised; }   // 0 = put away, 1 = fully raised
    float Recoil() const { return m_Recoil; }   // 0..1, how much the gun is kicked right now

    int Ammo() const { return m_Ammo; }         // rounds in the gun
    int Reserve() const { return reserve; }     // spare rounds
    bool IsReloading() const { return m_Reloading; }
    float ReloadProgress() const { return m_Reloading ? std::min(m_ReloadTimer / reloadTime, 1.0f) : 0.0f; }

    void StartReload()
    {
        if (m_Equipped && m_Raised > 0.9f && !m_Reloading && m_Ammo < magazineSize && reserve > 0)
        {
            m_Reloading = true;
            m_ReloadTimer = 0.0f;
        }
    }

    // Call once per frame. Returns true on the frame a shot is fired.
    bool Update(float deltaTime, bool fireHeld, bool firePressed)
    {
        float target = m_Equipped ? 1.0f : 0.0f;
        if (m_Raised < target)
            m_Raised = std::min(target, m_Raised + equipSpeed * deltaTime);
        else if (m_Raised > target)
            m_Raised = std::max(target, m_Raised - equipSpeed * deltaTime);

        m_Recoil = std::max(0.0f, m_Recoil - recoilRecovery * deltaTime);
        m_Cooldown = std::max(0.0f, m_Cooldown - deltaTime);

        if (m_Reloading)
        {
            m_ReloadTimer += deltaTime;
            if (m_ReloadTimer >= reloadTime)
            {
                int taken = std::min(magazineSize - m_Ammo, reserve);
                m_Ammo += taken;
                reserve -= taken;
                m_Reloading = false;
                m_ReloadTimer = 0.0f;
            }
            return false;       // can't shoot while reloading
        }

        bool wantsToFire = automatic ? fireHeld : firePressed;
        if (m_Equipped && m_Raised > 0.9f && wantsToFire && m_Cooldown <= 0.0f)
        {
            if (m_Ammo <= 0)
            {
                if (firePressed)
                {
                    StartReload();      // clicking an empty gun reloads it
                }
                return false;
            }

            --m_Ammo;
            m_Cooldown = 1.0f / fireRate;
            m_Recoil = std::min(1.0f, m_Recoil + recoilPerShot);
            return true;
        }
        return false;
    }

private:
    bool m_Equipped = false;
    bool m_Reloading = false;
    int m_Ammo = 12;
    float m_Raised = 0.0f;
    float m_Recoil = 0.0f;
    float m_Cooldown = 0.0f;
    float m_ReloadTimer = 0.0f;
};