        // ============== BOSS专区功能 ==============
        window.bossList = [];  // 存储BOSS列表
        window.selectedBossId = 0;  // 当前选中的BOSS ID

        /**
         * 初始化BOSS列表（从C++调用）
         * @param {Object|string} data - BOSS数据对象或JSON字符串
         */
        window.initBossList = function(data) {
            try {
                const bossData = typeof data === 'string' ? JSON.parse(data) : data;
                // 支持数组格式或对象格式
                window.bossList = Array.isArray(bossData) ? bossData : (bossData.bosses || []);
                window.renderBossSelect();
            } catch (e) {
                console.error('解析BOSS数据失败:', e);
            }
        };

        // 全局变量：BOSS列表缓存
        var cachedBossList = [];  // 缓存BOSS列表，避免重复遍历
        var isSelectingBoss = false;  // 防止选择时触发过滤

        /**
         * 渲染BOSS下拉选择框
         */
        window.renderBossSelect = function() {
            const select = document.getElementById('boss-select');
            if (!select) return;

            // 保存当前选中的值
            const currentValue = select.value;

            // 缓存BOSS列表
            cachedBossList = [...window.bossList];

            select.innerHTML = '';

            // 添加默认选项
            const defaultOption = document.createElement('option');
            defaultOption.value = '0';
            defaultOption.textContent = '-- 请选择BOSS --';
            select.appendChild(defaultOption);

            // 添加BOSS选项
            window.bossList.forEach(boss => {
                const option = document.createElement('option');
                option.value = boss.id;
                option.textContent = `${boss.name} (ID: ${boss.id})`;
                select.appendChild(option);
            });

            // 恢复之前选中的值
            if (currentValue && select.querySelector(`option[value="${currentValue}"]`)) {
                select.value = currentValue;
            }
        };

        /**
         * 根据搜索框内容过滤BOSS选项
         */
        window.filterBossSelect = function() {
            // 如果正在选择BOSS，不执行过滤
            if (isSelectingBoss) return;

            const searchInput = document.getElementById('boss-search-input');
            const select = document.getElementById('boss-select');
            if (!searchInput || !select) return;

            const keyword = searchInput.value.toLowerCase().trim();
            const currentValue = select.value;

            // 清空选项
            select.innerHTML = '';

            // 添加默认选项
            const defaultOption = document.createElement('option');
            defaultOption.value = '0';
            defaultOption.textContent = '-- 请选择BOSS --';
            select.appendChild(defaultOption);

            // 过滤并添加BOSS选项
            const filteredBosses = keyword
                ? cachedBossList.filter(boss =>
                    boss.name.toLowerCase().includes(keyword) ||
                    boss.id.toString().includes(keyword)
                )
                : cachedBossList;

            filteredBosses.forEach(boss => {
                const option = document.createElement('option');
                option.value = boss.id;
                option.textContent = `${boss.name} (ID: ${boss.id})`;
                select.appendChild(option);
            });

            // 尝试恢复之前选中的值
            if (currentValue && select.querySelector(`option[value="${currentValue}"]`)) {
                select.value = currentValue;
            }
        };

        /**
         * 选择BOSS
         */
        window.selectBoss = function(bossId) {
            const bossIdNum = parseInt(bossId, 10);
            window.selectedBossId = bossIdNum;

            const info = document.getElementById('selected-boss-info');

            if (bossIdNum === 0) {
                if (info) info.textContent = '请选择一个BOSS';
                return;
            }

            // 查找BOSS信息
            const boss = window.bossList.find(b => b.id === bossIdNum);
            if (boss) {
                if (info) {
                    info.innerHTML = `已选择: <span style="color: var(--color-primary); font-weight: 600;">${boss.name}</span> (ID: ${boss.id})`;
                }

                // 设置标志位，防止清空搜索框时触发过滤
                isSelectingBoss = true;

                // 清空搜索框，显示所有BOSS列表，避免选中的BOSS消失
                const searchInput = document.getElementById('boss-search-input');
                if (searchInput) {
                    searchInput.value = '';
                }

                // 重新渲染完整的BOSS列表
                const select = document.getElementById('boss-select');
                if (select) {
                    select.innerHTML = '';

                    // 添加默认选项
                    const defaultOption = document.createElement('option');
                    defaultOption.value = '0';
                    defaultOption.textContent = '-- 请选择BOSS --';
                    select.appendChild(defaultOption);

                    // 添加所有BOSS选项
                    window.bossList.forEach(b => {
                        const option = document.createElement('option');
                        option.value = b.id;
                        option.textContent = `${b.name} (ID: ${b.id})`;
                        select.appendChild(option);
                    });

                    // 设置选中的值
                    select.value = bossIdNum;
                }

                // 延迟重置标志位，确保所有操作完成
                setTimeout(function() {
                    isSelectingBoss = false;
                }, 100);
            }
        };

        /**
         * 进入BOSS战斗
         */
        window.enterBossBattle = function() {
            if (window.selectedBossId === 0) {
                if (window.updateHelperText) {
                    window.updateHelperText('请先选择一个BOSS');
                }
                return;
            }

            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({
                    type: 'enter_boss_battle',
                    bossId: window.selectedBossId
                });

                if (window.updateHelperText) {
                    const boss = window.bossList.find(b => b.id === window.selectedBossId);
                    window.updateHelperText(`正在进入BOSS战斗: ${boss ? boss.name : window.selectedBossId}`);
                }
            }
        };

        /**
         * 显示更新对话框
         */
